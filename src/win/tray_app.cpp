#include "win/tray_app.h"

#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <vector>

#include "../resources/resource.h"
#include "core/placement.h"
#include "win/wic_gif_loader.h"
#include "win/win_utils.h"

namespace win {

struct GifLoadRequest {
    uint64_t key = 0;
    uint64_t request_id = 0;
    uint64_t folder_gen = 0;
    std::filesystem::path gif_folder;
    bool rescan_folder = false;
    std::vector<std::filesystem::path> candidates;
    HWND dialog_hwnd = nullptr;
    core::Rect dialog_rect;
    core::Rect work_area;
    double dpi_scale = 1.0;
    core::PlacementOptions placement_opts;
    bool is_in_window_uia = false;
    std::shared_ptr<IUIAutomationElement> uia_element;
};

struct GifLoadResult {
    uint64_t key = 0;
    uint64_t request_id = 0;
    uint64_t folder_gen = 0;
    bool loaded_ok = false;
    bool dialog_gone = false;
    bool has_updated_uia_rect = false;
    core::Rect updated_uia_rect;
    std::filesystem::path chosen_path;
    core::PlacementResult placement;
    core::AnimatedGif anim;
    bool has_fresh_scan = false;
    std::vector<std::filesystem::path> fresh_files;
};

struct GifLoadSharedState {
    std::mutex mtx;
    std::atomic<bool> stopping{false};
    HWND controller_hwnd = nullptr;
    HANDLE wake_event = nullptr;
    HANDLE stop_event = nullptr;
    std::deque<GifLoadRequest> queue;

    bool Init(HWND ctrl) {
        controller_hwnd = ctrl;
        wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return wake_event != nullptr && stop_event != nullptr;
    }

    ~GifLoadSharedState() {
        if (wake_event) {
            CloseHandle(wake_event);
            wake_event = nullptr;
        }
        if (stop_event) {
            CloseHandle(stop_event);
            stop_event = nullptr;
        }
    }
};

namespace {

constexpr wchar_t kTrayClassName[] = L"GifInDialogTrayClass";
constexpr wchar_t kTestDialogTitle[] = L"GIF in Dialog Test";

enum MenuCmd : UINT {
    kCmdStatus = 1000,
    kCmdTogglePause = 1001,
    kCmdTestGif = 1002,
    kCmdSelectFolder = 1003,
    kCmdOpenFolder = 1004,
    kCmdEditConfig = 1005,
    kCmdReload = 1006,
    kCmdModeAllAlerts = 1007,
    kCmdModeConfirmOnly = 1008,
    kCmdAutoStart = 1009,
    kCmdExit = 1010,
};

double RectOverlapRatio(const core::Rect& a, const core::Rect& b) {
    if (a.empty() || b.empty()) return 0.0;
    const int ix0 = std::max(a.left, b.left);
    const int iy0 = std::max(a.top, b.top);
    const int ix1 = std::min(a.right, b.right);
    const int iy1 = std::min(a.bottom, b.bottom);
    if (ix1 <= ix0 || iy1 <= iy0) return 0.0;
    const double inter = static_cast<double>(ix1 - ix0) * (iy1 - iy0);
    const double area_a = static_cast<double>(a.width()) * a.height();
    const double area_b = static_cast<double>(b.width()) * b.height();
    const double min_area = std::min(area_a, area_b);
    return min_area > 0.0 ? (inter / min_area) : 0.0;
}

std::filesystem::path GetAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", buf, ARRAYSIZE(buf));
    if (len > 0 && len < ARRAYSIZE(buf)) {
        return std::filesystem::path(buf) / L"GifInDialog";
    }
    return GetExecutableDir();
}

}  // namespace

TrayApp::TrayApp(HINSTANCE instance, core::CliOptions cli_opts)
    : instance_(instance), cli_opts_(std::move(cli_opts)) {}

TrayApp::~TrayApp() {
    watcher_.Stop();
    StopGifLoader();
    active_overlays_.clear();
    RemoveTrayIcon();
    if (hwnd_) {
        DrainQueuedEvents(hwnd_);
        if (IsWindow(hwnd_)) {
            DestroyWindow(hwnd_);
        }
        hwnd_ = nullptr;
    }
    if (tray_icon_) {
        if (owns_tray_icon_) {
            DestroyIcon(tray_icon_);
        }
        tray_icon_ = nullptr;
        owns_tray_icon_ = false;
    }
}

bool TrayApp::Initialize() {
    if (!GifOverlayWindow::RegisterWindowClass(instance_)) {
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TrayApp::WndProc;
    wc.hInstance = instance_;
    wc.lpszClassName = kTrayClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    InitPathsAndConfig();

    // Hidden top-level toolwindow (not HWND_MESSAGE) so we receive TaskbarCreated broadcasts
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kTrayClassName, L"GIF in Dialog Controller",
                            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance_, this);
    if (!hwnd_) {
        return false;
    }

    wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");

    tray_icon_ = static_cast<HICON>(
        LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (tray_icon_) {
        owns_tray_icon_ = true;
    } else {
        tray_icon_ = LoadIconW(nullptr, IDI_APPLICATION);
        owns_tray_icon_ = false;
    }

    if (!cfg_.no_tray) {
        AddTrayIcon();
    }

    if (!watcher_.Start(hwnd_)) {
        DebugLog("ERROR: DialogWatcher::Start failed; no WinEvent hooks were installed.");
        if (!cfg_.no_tray) {
            MessageBoxW(nullptr,
                        L"GIF in Dialog could not install Windows event hooks and cannot watch for dialogs.",
                        L"GIF in Dialog",
                        MB_OK | MB_ICONERROR);
        }
        return false;
    }
    StartGifLoader();
    DebugLog("GIF in Dialog initialized. GIF folder=" + WideToUtf8(resolved_gif_folder_.wstring()) +
             " count=" + std::to_string(picker_.Count()));
    return true;
}

int TrayApp::RunMessageLoop() {
    MSG msg{};
    BOOL ret = 0;
    while ((ret = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (ret == -1) {
        DebugLog("GetMessageW failed with error " + std::to_string(GetLastError()));
        return 1;
    }
    return static_cast<int>(msg.wParam);
}

std::filesystem::path TrayApp::ResolveGifFolderPath(const std::string& raw) const {
    const std::filesystem::path p(Utf8ToWide(raw));
    if (p.is_absolute()) {
        return p;
    }
    std::error_code ec;
    if (IsDirectoryWritable(exe_dir_) || (std::filesystem::exists(exe_dir_ / p, ec) && !ec)) {
        return exe_dir_ / p;
    }
    return GetAppDataDir() / p;
}

void TrayApp::InitPathsAndConfig() {
    exe_dir_ = GetExecutableDir();

    if (!cli_opts_.config_path.empty()) {
        config_path_ = std::filesystem::path(Utf8ToWide(cli_opts_.config_path));
    } else {
        const auto portable_cfg = exe_dir_ / L"config.ini";
        std::error_code cfg_ec;
        if ((std::filesystem::exists(portable_cfg, cfg_ec) && !cfg_ec) || IsDirectoryWritable(exe_dir_)) {
            config_path_ = portable_cfg;
        } else {
            const auto app_dir = GetAppDataDir();
            std::error_code ec;
            std::filesystem::create_directories(app_dir, ec);
            config_path_ = app_dir / L"config.ini";
        }
    }

    persisted_cfg_ = core::AppConfig{};
    const bool loaded = core::LoadConfigFile(config_path_, persisted_cfg_);
    cfg_ = persisted_cfg_;
    core::ApplyCliOverrides(cfg_, cli_opts_);
    if (!cfg_.debug_log_path.empty()) {
        SetDebugLogPath(cfg_.debug_log_path);
    }

    resolved_gif_folder_ = ResolveGifFolderPath(cfg_.gif_folder);
    std::error_code ec;
    const bool folder_existed = std::filesystem::exists(resolved_gif_folder_, ec);
    std::filesystem::create_directories(resolved_gif_folder_, ec);
    if (!loaded || !folder_existed) {
        BootstrapSampleGifs();
    }

    if (!loaded) {
        SaveCurrentConfig();
    }
    ++gif_folder_gen_;
    picker_.SetFolder(resolved_gif_folder_);
    last_gif_scan_tick_ = GetTickCount64();
}

void TrayApp::BootstrapSampleGifs() {
    const auto sample_dir = exe_dir_ / L"sample_gifs";
    std::error_code ec;
    if (!std::filesystem::exists(sample_dir, ec) || ec ||
        !std::filesystem::is_directory(sample_dir, ec) || ec) {
        return;
    }
    // Only seed sample GIFs if target folder has no .gif files yet
    core::GifPicker probe;
    probe.SetFolder(resolved_gif_folder_);
    if (probe.Count() > 0) {
        return;
    }
    std::filesystem::directory_iterator it(sample_dir, ec);
    std::filesystem::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        std::error_code entry_ec;
        if (entry.is_regular_file(entry_ec) && !entry_ec) {
            const auto ext = entry.path().extension().native();
            const bool is_gif = ext.size() == 4 && ext[0] == L'.' &&
                                (ext[1] == L'g' || ext[1] == L'G') &&
                                (ext[2] == L'i' || ext[2] == L'I') &&
                                (ext[3] == L'f' || ext[3] == L'F');
            if (is_gif) {
                const auto dst = resolved_gif_folder_ / entry.path().filename();
                std::error_code copy_ec;
                std::filesystem::copy_file(entry.path(), dst,
                                           std::filesystem::copy_options::skip_existing, copy_ec);
            }
        }
    }
}

void TrayApp::ReloadPersistedFromDisk() {
    core::AppConfig disk_cfg;
    if (core::LoadConfigFile(config_path_, disk_cfg)) {
        persisted_cfg_ = std::move(disk_cfg);
    }
}

void TrayApp::ApplyPersistedToRuntime(bool force_rescan) {
    cfg_ = persisted_cfg_;
    core::ApplyCliOverrides(cfg_, cli_opts_);
    if (!cfg_.debug_log_path.empty()) {
        SetDebugLogPath(cfg_.debug_log_path);
    }
    const auto next_folder = ResolveGifFolderPath(cfg_.gif_folder);
    if (force_rescan || next_folder != resolved_gif_folder_) {
        resolved_gif_folder_ = next_folder;
        std::error_code ec;
        std::filesystem::create_directories(resolved_gif_folder_, ec);
        ++gif_folder_gen_;
        picker_.SetFolder(resolved_gif_folder_);
        last_gif_scan_tick_ = GetTickCount64();
    }
}

void TrayApp::SaveCurrentConfig() {
    std::error_code ec;
    if (!config_path_.parent_path().empty()) {
        std::filesystem::create_directories(config_path_.parent_path(), ec);
    }
    core::SaveConfigFile(config_path_, persisted_cfg_);
}

void TrayApp::ReloadConfigAndGifs() {
    core::AppConfig next_persisted;
    core::LoadConfigFile(config_path_, next_persisted);
    persisted_cfg_ = std::move(next_persisted);
    ApplyPersistedToRuntime(true);
    UpdateTrayTooltip();
}

void TrayApp::StartGifLoader() {
    StopGifLoader();
    auto state = std::make_shared<GifLoadSharedState>();
    if (!state->Init(hwnd_)) {
        DebugLog("Failed to create GIF loader synchronization events");
        return;
    }
    auto* thread_arg = new std::shared_ptr<GifLoadSharedState>(state);
    loader_thread_ = CreateThread(nullptr, 0, GifLoaderThreadProc, thread_arg, 0, nullptr);
    if (loader_thread_) {
        loader_state_ = std::move(state);
    } else {
        delete thread_arg;
        DebugLog("Failed to start background GIF loader thread");
    }
}

void TrayApp::StopGifLoader() {
    pending_loads_.clear();
    if (loader_state_) {
        loader_state_->stopping.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(loader_state_->mtx);
            loader_state_->queue.clear();
        }
        if (loader_state_->stop_event) {
            SetEvent(loader_state_->stop_event);
        }
    }
    if (loader_thread_) {
        WaitForSingleObject(loader_thread_, 3000);
        CloseHandle(loader_thread_);
        loader_thread_ = nullptr;
    }
    loader_state_.reset();
}

DWORD WINAPI TrayApp::GifLoaderThreadProc(LPVOID param) {
    std::unique_ptr<std::shared_ptr<GifLoadSharedState>> state_holder(
        static_cast<std::shared_ptr<GifLoadSharedState>*>(param));
    if (state_holder && *state_holder) {
        RunGifLoaderLoop(*state_holder);
    }
    return 0;
}

void TrayApp::RunGifLoaderLoop(std::shared_ptr<GifLoadSharedState> state) {
    if (!state) return;

    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_init = SUCCEEDED(hr);
    if (!com_init && hr != RPC_E_CHANGED_MODE) {
        DebugLog("GIF loader CoInitializeEx failed");
        return;
    }

    std::mt19937 rng(std::random_device{}());
    HANDLE handles[2] = {state->stop_event, state->wake_event};

    while (!state->stopping.load(std::memory_order_acquire)) {
        GifLoadRequest req;
        bool have_req = false;
        {
            std::lock_guard<std::mutex> lock(state->mtx);
            if (!state->queue.empty()) {
                req = std::move(state->queue.front());
                state->queue.pop_front();
                have_req = true;
            }
        }
        if (!have_req) {
            const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (wait_res == WAIT_OBJECT_0 || state->stopping.load(std::memory_order_acquire)) {
                break;
            }
            continue;
        }

        auto* res = new GifLoadResult();
        res->key = req.key;
        res->request_id = req.request_id;
        res->folder_gen = req.folder_gen;

        const bool hwnd_still_open =
            !req.dialog_hwnd || (IsWindow(req.dialog_hwnd) && IsWindowVisible(req.dialog_hwnd));

        std::vector<std::filesystem::path> tried;
        auto try_load = [&](const std::filesystem::path& path) -> bool {
            if (state->stopping.load(std::memory_order_acquire)) {
                return false;
            }
            tried.push_back(path);
            core::PlacementResult pl;
            core::AnimatedGif anim;
            const bool ok = LoadGifWithWicSized(
                path.wstring(),
                [&](int nat_w, int nat_h, int& tw, int& th) {
                    pl = core::ComputeOverlayPlacement(
                        req.dialog_rect, req.work_area, nat_w, nat_h, req.dpi_scale, req.placement_opts);
                    tw = pl.rect.width();
                    th = pl.rect.height();
                },
                anim,
                &state->stopping);
            if (ok) {
                res->loaded_ok = true;
                res->chosen_path = path;
                res->placement = pl;
                res->anim = std::move(anim);
            }
            return ok;
        };

        if (!hwnd_still_open) {
            res->dialog_gone = true;
        } else {
            for (const auto& candidate : req.candidates) {
                if (try_load(candidate) || state->stopping.load(std::memory_order_acquire)) {
                    break;
                }
            }
        }

        if (!state->stopping.load(std::memory_order_acquire) &&
            (req.rescan_folder || (!res->dialog_gone && !res->loaded_ok))) {
            std::vector<std::filesystem::path> scanned;
            if (core::GifPicker::ScanFolder(req.gif_folder, scanned)) {
                res->has_fresh_scan = true;
                res->fresh_files = std::move(scanned);
            }
        }

        if (!state->stopping.load(std::memory_order_acquire) &&
            !res->dialog_gone && !res->loaded_ok && res->has_fresh_scan && !res->fresh_files.empty()) {
            std::vector<std::filesystem::path> untried;
            for (const auto& f : res->fresh_files) {
                if (std::find(tried.begin(), tried.end(), f) == tried.end()) {
                    untried.push_back(f);
                }
            }
            if (untried.size() > 1) {
                std::shuffle(untried.begin(), untried.end(), rng);
            }
            const size_t limit = std::min<size_t>(3, untried.size());
            for (size_t i = 0; i < limit; ++i) {
                if (try_load(untried[i]) || state->stopping.load(std::memory_order_acquire)) {
                    break;
                }
            }
        }

        if (!state->stopping.load(std::memory_order_acquire) &&
            res->loaded_ok && req.is_in_window_uia && req.uia_element) {
            BOOL offscreen = FALSE;
            RECT cur_rc{};
            if (FAILED(req.uia_element->get_CurrentIsOffscreen(&offscreen)) || offscreen ||
                FAILED(req.uia_element->get_CurrentBoundingRectangle(&cur_rc))) {
                res->dialog_gone = true;
                res->loaded_ok = false;
                res->anim.frames.clear();
            } else {
                const core::Rect live_r{cur_rc.left, cur_rc.top, cur_rc.right, cur_rc.bottom};
                if (live_r.empty()) {
                    res->dialog_gone = true;
                    res->loaded_ok = false;
                    res->anim.frames.clear();
                } else {
                    res->has_updated_uia_rect = true;
                    res->updated_uia_rect = live_r;
                }
            }
        }

        if (state->stopping.load(std::memory_order_acquire) ||
            !PostMessageW(state->controller_hwnd, WM_APP_GIF_LOADED, 0, reinterpret_cast<LPARAM>(res))) {
            delete res;
        }
    }

    if (com_init) {
        CoUninitialize();
    }
}

bool TrayApp::AddTrayIcon() {
    if (!hwnd_ || cfg_.no_tray) return false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY_ICON;
    nid.hIcon = tray_icon_;
    lstrcpynW(nid.szTip, L"GIF in Dialog", ARRAYSIZE(nid.szTip));
    tray_added_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    if (tray_added_) {
        UpdateTrayTooltip();
    }
    return tray_added_;
}

void TrayApp::UpdateTrayTooltip() {
    if (!tray_added_ || !hwnd_ || cfg_.no_tray) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    const size_t n = picker_.Count();
    wchar_t tip[128]{};
    if (!cfg_.enabled) {
        _snwprintf_s(tip, ARRAYSIZE(tip), _TRUNCATE, L"GIF in Dialog \u2014 Paused (%zu GIF%s)",
                     n, n == 1 ? L"" : L"s");
    } else if (n == 0) {
        _snwprintf_s(tip, ARRAYSIZE(tip), _TRUNCATE, L"GIF in Dialog \u2014 No GIFs in folder");
    } else {
        _snwprintf_s(tip, ARRAYSIZE(tip), _TRUNCATE, L"GIF in Dialog \u2014 Watching (%zu GIF%s)",
                     n, n == 1 ? L"" : L"s");
    }
    lstrcpynW(nid.szTip, tip, ARRAYSIZE(nid.szTip));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayApp::RemoveTrayIcon() {
    if (!tray_added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_added_ = false;
}

void TrayApp::ShowContextMenu() {
    picker_.Refresh();
    last_gif_scan_tick_ = GetTickCount64();
    UpdateTrayTooltip();

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    const size_t n = picker_.Count();
    wchar_t status[96]{};
    if (!cfg_.enabled) {
        _snwprintf_s(status, ARRAYSIZE(status), _TRUNCATE, L"Paused (%zu GIF%s)",
                     n, n == 1 ? L"" : L"s");
    } else if (n == 0) {
        _snwprintf_s(status, ARRAYSIZE(status), _TRUNCATE, L"Watching \u2014 No GIFs found");
    } else {
        _snwprintf_s(status, ARRAYSIZE(status), _TRUNCATE, L"Watching \u2014 %zu GIF%s",
                     n, n == 1 ? L"" : L"s");
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, kCmdStatus, status);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdTogglePause, cfg_.enabled ? L"Pause" : L"Resume");
    AppendMenuW(menu, MF_STRING, kCmdTestGif, L"Test GIF...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdSelectFolder, L"Select GIF Folder...");
    AppendMenuW(menu, MF_STRING, kCmdOpenFolder, L"Open GIF Folder");
    AppendMenuW(menu, MF_STRING, kCmdEditConfig, L"Edit Config (config.ini)");
    AppendMenuW(menu, MF_STRING, kCmdReload, L"Reload Config && GIFs");

    HMENU mode_menu = CreatePopupMenu();
    if (mode_menu) {
        AppendMenuW(mode_menu, MF_STRING | (cfg_.detection_mode == core::DetectionMode::AllAlerts ? MF_CHECKED : 0),
                    kCmdModeAllAlerts, L"All Small Alerts & Dialogs");
        AppendMenuW(mode_menu, MF_STRING | (cfg_.detection_mode == core::DetectionMode::ConfirmationsOnly ? MF_CHECKED : 0),
                    kCmdModeConfirmOnly, L"Confirmations Only (2+ buttons)");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(mode_menu), L"Detection Mode");
    }

    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0),
                kCmdAutoStart, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    const UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                    pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case kCmdTogglePause:
            OnToggleEnabled();
            break;
        case kCmdTestGif:
            TriggerTestDialog();
            break;
        case kCmdSelectFolder:
            OnSelectGifFolder();
            break;
        case kCmdOpenFolder:
            OnOpenGifFolder();
            break;
        case kCmdEditConfig:
            OnEditConfig();
            break;
        case kCmdReload:
            ReloadConfigAndGifs();
            break;
        case kCmdModeAllAlerts:
            OnSetDetectionMode(core::DetectionMode::AllAlerts);
            break;
        case kCmdModeConfirmOnly:
            OnSetDetectionMode(core::DetectionMode::ConfirmationsOnly);
            break;
        case kCmdAutoStart:
            OnToggleAutoStart();
            break;
        case kCmdExit:
            watcher_.Stop();
            StopGifLoader();
            active_overlays_.clear();
            if (hwnd_) {
                DrainQueuedEvents(hwnd_);
                DestroyWindow(hwnd_);
            }
            PostQuitMessage(0);
            break;
        default:
            break;
    }
}

void TrayApp::UntrackOverlay(const ActiveOverlay& ov) {
    if (ov.dialog_hwnd) {
        watcher_.RemoveTrackedHwnd(ov.dialog_hwnd);
    }
    if (ov.is_in_window_uia) {
        watcher_.RemoveTrackedUiaDialog(ov.key);
    }
}

void TrayApp::DrainQueuedEvents(HWND hwnd) {
    if (!hwnd) return;
    MSG m{};
    while (PeekMessageW(&m, hwnd, WM_APP_DIALOG_OPENED, WM_APP_DIALOG_CLOSED, PM_REMOVE)) {
        if (m.message == WM_APP_DIALOG_OPENED) {
            delete reinterpret_cast<DetectedDialogEvent*>(m.lParam);
        } else if (m.message == WM_APP_DIALOG_UPDATED) {
            delete reinterpret_cast<DialogUpdateEvent*>(m.lParam);
        } else if (m.message == WM_APP_DIALOG_CLOSED) {
            delete reinterpret_cast<DialogClosedEvent*>(m.lParam);
        }
    }
    while (PeekMessageW(&m, hwnd, WM_APP_GIF_LOADED, WM_APP_GIF_LOADED, PM_REMOVE)) {
        delete reinterpret_cast<GifLoadResult*>(m.lParam);
    }
}

void TrayApp::OnToggleEnabled() {
    const bool next_enabled = !cfg_.enabled;
    ReloadPersistedFromDisk();
    persisted_cfg_.enabled = next_enabled;
    ApplyPersistedToRuntime(false);
    SaveCurrentConfig();
    if (!cfg_.enabled) {
        for (auto it = pending_loads_.begin(); it != pending_loads_.end();) {
            if (!it->second.event || !it->second.event->is_explicit_test) {
                it = pending_loads_.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& kv : active_overlays_) {
            UntrackOverlay(kv.second);
        }
        active_overlays_.clear();
        UpdateWatchdogTimer();
    }
    UpdateTrayTooltip();
}

void TrayApp::OnSetDetectionMode(core::DetectionMode mode) {
    cli_opts_.has_mode = false;
    ReloadPersistedFromDisk();
    persisted_cfg_.detection_mode = mode;
    ApplyPersistedToRuntime(false);
    SaveCurrentConfig();
    UpdateTrayTooltip();
}

void TrayApp::OnToggleAutoStart() {
    SetAutoStartEnabled(!IsAutoStartEnabled());
}

void TrayApp::OnSelectGifFolder() {
    auto picked = PickFolderDialog(hwnd_, resolved_gif_folder_.wstring());
    if (!picked.has_value() || picked->empty()) {
        return;
    }
    const std::string utf8_folder = WideToUtf8(std::filesystem::path(*picked).wstring());
    cli_opts_.has_gif_folder = false;
    ReloadPersistedFromDisk();
    persisted_cfg_.gif_folder = utf8_folder;
    ApplyPersistedToRuntime(true);
    SaveCurrentConfig();
    UpdateTrayTooltip();
}

void TrayApp::OnOpenGifFolder() {
    std::error_code ec;
    std::filesystem::create_directories(resolved_gif_folder_, ec);
    ShellExecuteW(nullptr, L"open", resolved_gif_folder_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void TrayApp::OnEditConfig() {
    std::error_code ec;
    if (!std::filesystem::exists(config_path_, ec) && !ec) {
        SaveCurrentConfig();
    }
    ShellExecuteW(nullptr, L"open", config_path_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

DWORD WINAPI TrayApp::TestDialogThreadProc(LPVOID param) {
    HWND ctrl = static_cast<HWND>(param);
    MessageBoxW(nullptr,
                L"Here is a sample confirmation dialog!\n\nA small random GIF should appear beside it, move with it, and vanish when you close this box.",
                kTestDialogTitle,
                MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND);
    if (ctrl && IsWindow(ctrl)) {
        PostMessageW(ctrl, WM_APP_TEST_FINISHED, 0, 0);
    }
    return 0;
}

void TrayApp::TriggerTestDialog() {
    if (test_dialog_running_) {
        if (test_dialog_hwnd_ && IsWindow(test_dialog_hwnd_)) {
            SetForegroundWindow(test_dialog_hwnd_);
        }
        return;
    }
    test_dialog_running_ = true;
    test_dialog_hwnd_ = nullptr;
    test_find_attempts_ = 0;

    DWORD tid = 0;
    HANDLE th = CreateThread(nullptr, 0, TestDialogThreadProc, hwnd_, CREATE_SUSPENDED, &tid);
    if (th) {
        watcher_.WatchOwnProcessThread(tid);
        ResumeThread(th);
        CloseHandle(th);
        SetTimer(hwnd_, kTestFindTimerId, 30, nullptr);
    } else {
        test_dialog_running_ = false;
    }
}

bool TrayApp::IsDuplicateCandidate(const DetectedDialogEvent& ev) const {
    if (active_overlays_.count(ev.key) != 0 || pending_loads_.count(ev.key) != 0) {
        return true;
    }
    auto matches = [&](HWND existing_target, HWND existing_dialog, DWORD existing_pid,
                       const core::Rect& existing_rect) {
        if (ev.dialog_hwnd && existing_dialog == ev.dialog_hwnd) {
            return true;
        }
        if (ev.target_hwnd && existing_target == ev.target_hwnd &&
            (existing_dialog == ev.target_hwnd || ev.dialog_hwnd == existing_target)) {
            return true;
        }
        if (ev.pid != 0 && existing_pid == ev.pid &&
            RectOverlapRatio(existing_rect, ev.candidate.rect) > 0.80) {
            return true;
        }
        return false;
    };
    for (const auto& kv : active_overlays_) {
        const auto& existing = kv.second;
        if (matches(existing.target_hwnd, existing.dialog_hwnd, existing.pid, existing.dialog_rect)) {
            return true;
        }
    }
    for (const auto& kv : pending_loads_) {
        const auto& existing = kv.second.event;
        if (existing &&
            matches(existing->target_hwnd, existing->dialog_hwnd, existing->pid, existing->candidate.rect)) {
            return true;
        }
    }
    return false;
}

void TrayApp::OnDialogOpened(std::unique_ptr<DetectedDialogEvent> ev) {
    if (!ev) return;
    if (!cfg_.enabled && !ev->is_explicit_test) return;
    if (active_overlays_.size() + pending_loads_.size() >= kMaxActiveOverlays) return;
    if (IsDuplicateCandidate(*ev)) return;

    core::AppConfig eval_cfg = cfg_;
    if (ev->is_explicit_test) {
        eval_cfg.enabled = true;
    }
    const auto cls_res = core::ClassifyDialog(ev->candidate, eval_cfg);
    DebugLog("Candidate title=\"" + ev->candidate.title + "\" cls=" + ev->candidate.class_name +
             " proc=" + ev->candidate.process_name +
             " btns=" + std::to_string(ev->candidate.button_count) +
             " rect=" + std::to_string(ev->candidate.rect.width()) + "x" +
             std::to_string(ev->candidate.rect.height()) +
             " -> " + (cls_res.should_show ? "SHOW" : "SKIP") + " (" + cls_res.reason + ")");

    if (!cls_res.should_show) {
        return;
    }
    if (!loader_state_ || loader_state_->stopping.load(std::memory_order_acquire)) {
        return;
    }

    const core::Rect work_area = GetMonitorWorkAreaForRect(ev->candidate.rect);
    core::PlacementOptions popt;
    popt.preferred_side = cfg_.preferred_side;
    popt.gap_px = cfg_.gap_px;
    popt.min_size_px = cfg_.min_gif_size_px;
    popt.max_size_px = cfg_.max_gif_size_px;
    popt.match_dialog_height = cfg_.match_dialog_height;

    const ULONGLONG now = GetTickCount64();
    const bool need_rescan =
        (picker_.Count() == 0) || (now - last_gif_scan_tick_ >= kGifRescanCooldownMs);
    const uint64_t req_id = ++next_load_request_id_;
    const uint64_t key = ev->key;

    GifLoadRequest req;
    req.key = key;
    req.request_id = req_id;
    req.folder_gen = gif_folder_gen_;
    req.gif_folder = resolved_gif_folder_;
    req.rescan_folder = need_rescan;
    req.candidates = picker_.PickCandidatesCached(3);
    req.dialog_hwnd = ev->dialog_hwnd;
    req.dialog_rect = ev->candidate.rect;
    req.work_area = work_area;
    req.dpi_scale = ev->candidate.dpi_scale;
    req.placement_opts = popt;
    req.is_in_window_uia = ev->is_in_window_uia;
    req.uia_element = ev->uia_element;

    pending_loads_[key] = PendingLoad{req_id, std::move(ev)};
    {
        std::lock_guard<std::mutex> lock(loader_state_->mtx);
        loader_state_->queue.push_back(std::move(req));
    }
    SetEvent(loader_state_->wake_event);
}

void TrayApp::OnGifLoaded(std::unique_ptr<GifLoadResult> res) {
    if (!res) return;

    if (res->has_fresh_scan && res->folder_gen == gif_folder_gen_) {
        picker_.ApplyScannedFiles(std::move(res->fresh_files));
        last_gif_scan_tick_ = GetTickCount64();
    }

    auto pit = pending_loads_.find(res->key);
    if (pit == pending_loads_.end() || pit->second.request_id != res->request_id) {
        if (res->has_fresh_scan) {
            UpdateTrayTooltip();
        }
        return;
    }

    std::unique_ptr<DetectedDialogEvent> ev = std::move(pit->second.event);
    pending_loads_.erase(pit);

    if (!res->loaded_ok || res->dialog_gone || !ev) {
        UpdateTrayTooltip();
        return;
    }

    if (res->folder_gen == gif_folder_gen_ && !res->chosen_path.empty()) {
        picker_.MarkPicked(res->chosen_path);
    }

    if (!cfg_.enabled && !ev->is_explicit_test) return;
    if (active_overlays_.size() >= kMaxActiveOverlays) return;
    if (IsDuplicateCandidate(*ev)) return;

    core::Rect live_rect = ev->candidate.rect;
    double live_dpi = ev->candidate.dpi_scale;
    bool rect_changed = false;

    if (ev->dialog_hwnd) {
        if (!IsWindow(ev->dialog_hwnd) || !IsWindowVisible(ev->dialog_hwnd) ||
            IsIconic(ev->dialog_hwnd) || IsWindowCloaked(ev->dialog_hwnd)) {
            UpdateTrayTooltip();
            return;
        }
        const core::Rect cur_rc = GetVisibleWindowRect(ev->dialog_hwnd);
        if (!cur_rc.empty() &&
            (cur_rc.left != live_rect.left || cur_rc.top != live_rect.top ||
             cur_rc.right != live_rect.right || cur_rc.bottom != live_rect.bottom)) {
            live_rect = cur_rc;
            live_dpi = GetWindowDpiScale(ev->dialog_hwnd);
            rect_changed = true;
        }
    } else if (ev->target_hwnd) {
        if (!IsWindow(ev->target_hwnd) || !IsWindowVisible(ev->target_hwnd) ||
            IsIconic(ev->target_hwnd)) {
            UpdateTrayTooltip();
            return;
        }
    }

    if (res->has_updated_uia_rect && !res->updated_uia_rect.empty() &&
        (res->updated_uia_rect.left != live_rect.left ||
         res->updated_uia_rect.top != live_rect.top ||
         res->updated_uia_rect.right != live_rect.right ||
         res->updated_uia_rect.bottom != live_rect.bottom)) {
        live_rect = res->updated_uia_rect;
        rect_changed = true;
    }

    core::PlacementResult placement = res->placement;
    if (rect_changed) {
        const core::Rect work_area = GetMonitorWorkAreaForRect(live_rect);
        const int gw = res->anim.target_width;
        const int gh = res->anim.target_height;
        core::PlacementOptions popt;
        popt.preferred_side = cfg_.preferred_side;
        popt.gap_px = static_cast<int>(std::lround(cfg_.gap_px * std::max(0.5, live_dpi)));
        popt.min_size_px = std::max(gw, gh);
        popt.max_size_px = std::max(gw, gh);
        popt.match_dialog_height = false;
        placement = core::ComputeOverlayPlacement(live_rect, work_area, gw, gh, 1.0, popt);
    }

    if (ev->is_in_window_uia) {
        if (!watcher_.AddTrackedUiaDialog(ev->key, ev->target_hwnd, ev->uia_element,
                                          live_rect, live_dpi)) {
            return;
        }
    }

    auto overlay = std::make_unique<GifOverlayWindow>();
    if (!overlay->CreateAndShow(instance_, std::move(res->anim), placement.rect, ev->target_hwnd)) {
        if (ev->is_in_window_uia) {
            watcher_.RemoveTrackedUiaDialog(ev->key);
        }
        return;
    }

    if (ev->dialog_hwnd) {
        watcher_.AddTrackedHwnd(ev->dialog_hwnd);
        if (ev->is_explicit_test) {
            test_dialog_hwnd_ = ev->dialog_hwnd;
        }
    }

    ActiveOverlay entry;
    entry.key = ev->key;
    entry.target_hwnd = ev->target_hwnd;
    entry.dialog_hwnd = ev->dialog_hwnd;
    entry.pid = ev->pid;
    entry.is_in_window_uia = ev->is_in_window_uia;
    entry.dialog_rect = live_rect;
    entry.overlay = std::move(overlay);
    active_overlays_[ev->key] = std::move(entry);

    UpdateWatchdogTimer();
    UpdateTrayTooltip();
}

void TrayApp::OnDialogUpdated(std::unique_ptr<DialogUpdateEvent> ev) {
    if (!ev) return;
    if (ev->rect.empty()) return;
    auto pit = pending_loads_.find(ev->key);
    if (pit != pending_loads_.end() && pit->second.event) {
        pit->second.event->candidate.rect = ev->rect;
        pit->second.event->candidate.dpi_scale = ev->dpi_scale;
        return;
    }
    auto it = active_overlays_.find(ev->key);
    if (it == active_overlays_.end()) return;

    it->second.dialog_rect = ev->rect;
    const core::Rect work_area = GetMonitorWorkAreaForRect(ev->rect);

    // Preserve loaded GIF pixel size while dragging across screen
    const int gw = it->second.overlay->GifWidth();
    const int gh = it->second.overlay->GifHeight();
    core::PlacementOptions popt;
    popt.preferred_side = cfg_.preferred_side;
    popt.gap_px = static_cast<int>(std::lround(cfg_.gap_px * std::max(0.5, ev->dpi_scale)));
    popt.min_size_px = std::max(gw, gh);
    popt.max_size_px = std::max(gw, gh);
    popt.match_dialog_height = false;

    const auto pl = core::ComputeOverlayPlacement(ev->rect, work_area, gw, gh, 1.0, popt);
    it->second.overlay->MoveTo(pl.rect);
    it->second.overlay->SyncZOrder(it->second.target_hwnd);
}

void TrayApp::OnDialogClosed(std::unique_ptr<DialogClosedEvent> ev) {
    if (!ev) return;
    if (pending_loads_.erase(ev->key) == 0 && ev->dialog_hwnd) {
        for (auto piter = pending_loads_.begin(); piter != pending_loads_.end();) {
            if (piter->second.event && piter->second.event->dialog_hwnd == ev->dialog_hwnd) {
                piter = pending_loads_.erase(piter);
            } else {
                ++piter;
            }
        }
    }
    auto it = active_overlays_.find(ev->key);
    if (it == active_overlays_.end() && ev->dialog_hwnd) {
        for (auto iter = active_overlays_.begin(); iter != active_overlays_.end(); ++iter) {
            if (iter->second.dialog_hwnd == ev->dialog_hwnd) {
                it = iter;
                break;
            }
        }
    }
    if (it != active_overlays_.end()) {
        UntrackOverlay(it->second);
        active_overlays_.erase(it);
        UpdateWatchdogTimer();
    }
}

void TrayApp::OnForegroundChanged() {
    RunWatchdog();
    for (auto& kv : active_overlays_) {
        kv.second.overlay->SyncZOrder(kv.second.target_hwnd);
    }
}

void TrayApp::RunWatchdog() {
    std::vector<uint64_t> stale;
    for (const auto& kv : active_overlays_) {
        const HWND th = kv.second.target_hwnd;
        if (th && (!IsWindow(th) || !IsWindowVisible(th))) {
            stale.push_back(kv.first);
        }
    }
    for (uint64_t key : stale) {
        auto it = active_overlays_.find(key);
        if (it != active_overlays_.end()) {
            UntrackOverlay(it->second);
            active_overlays_.erase(it);
        }
    }
    if (!stale.empty()) {
        UpdateWatchdogTimer();
    }
}

void TrayApp::UpdateWatchdogTimer() {
    if (!hwnd_) return;
    if (active_overlays_.empty()) {
        KillTimer(hwnd_, kWatchdogTimerId);
    } else {
        SetTimer(hwnd_, kWatchdogTimerId, 500, nullptr);
    }
}

LRESULT CALLBACK TrayApp::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayApp::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (wm_taskbar_created_ != 0 && msg == wm_taskbar_created_) {
        if (!cfg_.no_tray) {
            AddTrayIcon();
        }
        return 0;
    }

    switch (msg) {
        case WM_APP_TRAY_ICON:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                ShowContextMenu();
            } else if (lp == WM_LBUTTONDBLCLK) {
                OnOpenGifFolder();
            }
            return 0;

        case WM_APP_DIALOG_OPENED: {
            std::unique_ptr<DetectedDialogEvent> ev(reinterpret_cast<DetectedDialogEvent*>(lp));
            OnDialogOpened(std::move(ev));
            return 0;
        }
        case WM_APP_GIF_LOADED: {
            std::unique_ptr<GifLoadResult> res(reinterpret_cast<GifLoadResult*>(lp));
            OnGifLoaded(std::move(res));
            return 0;
        }
        case WM_APP_DIALOG_UPDATED: {
            std::unique_ptr<DialogUpdateEvent> ev(reinterpret_cast<DialogUpdateEvent*>(lp));
            OnDialogUpdated(std::move(ev));
            return 0;
        }
        case WM_APP_DIALOG_CLOSED: {
            std::unique_ptr<DialogClosedEvent> ev(reinterpret_cast<DialogClosedEvent*>(lp));
            OnDialogClosed(std::move(ev));
            return 0;
        }
        case WM_APP_FOREGROUND_CHANGED:
            OnForegroundChanged();
            return 0;

        case WM_APP_TEST_FINISHED:
            KillTimer(hwnd, kTestFindTimerId);
            watcher_.UnwatchOwnProcessThread();
            if (test_dialog_hwnd_) {
                auto ev = std::make_unique<DialogClosedEvent>();
                ev->key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(test_dialog_hwnd_));
                ev->dialog_hwnd = test_dialog_hwnd_;
                OnDialogClosed(std::move(ev));
            }
            test_dialog_hwnd_ = nullptr;
            test_dialog_running_ = false;
            return 0;

        case WM_TIMER:
            if (wp == DialogWatcher::kInspectCoalesceTimerId) {
                watcher_.ProcessCoalescedInspections();
                return 0;
            }
            if (wp == kWatchdogTimerId) {
                RunWatchdog();
                return 0;
            }
            if (wp == kTestFindTimerId) {
                HWND found = FindWindowW(L"#32770", kTestDialogTitle);
                if (found) {
                    DWORD pid = 0;
                    GetWindowThreadProcessId(found, &pid);
                    if (pid == GetCurrentProcessId() && IsWindowVisible(found)) {
                        KillTimer(hwnd, kTestFindTimerId);
                        test_dialog_hwnd_ = found;
                        watcher_.InspectExplicitHwnd(found);
                        return 0;
                    }
                }
                if (++test_find_attempts_ > 40) {
                    KillTimer(hwnd, kTestFindTimerId);
                }
                return 0;
            }
            break;

        case WM_DESTROY:
            KillTimer(hwnd, DialogWatcher::kInspectCoalesceTimerId);
            KillTimer(hwnd, kWatchdogTimerId);
            KillTimer(hwnd, kTestFindTimerId);
            RemoveTrayIcon();
            DrainQueuedEvents(hwnd);
            return 0;

        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (hwnd_ == hwnd) {
                hwnd_ = nullptr;
            }
            break;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace win
