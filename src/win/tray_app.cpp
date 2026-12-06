#include "win/tray_app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../resources/resource.h"
#include "core/placement.h"
#include "win/wic_gif_loader.h"
#include "win/win_utils.h"

namespace win {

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

    watcher_.Start(hwnd_);
    DebugLog("GIF in Dialog initialized. GIF folder=" + WideToUtf8(resolved_gif_folder_.wstring()) +
             " count=" + std::to_string(picker_.Count()));
    return true;
}

int TrayApp::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

std::filesystem::path TrayApp::ResolveGifFolderPath(const std::string& raw) const {
    const std::filesystem::path p(Utf8ToWide(raw));
    if (p.is_absolute()) {
        return p;
    }
    if (IsDirectoryWritable(exe_dir_) || std::filesystem::exists(exe_dir_ / p)) {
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
        if (std::filesystem::exists(portable_cfg) || IsDirectoryWritable(exe_dir_)) {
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
    picker_.SetFolder(resolved_gif_folder_);
}

void TrayApp::BootstrapSampleGifs() {
    const auto sample_dir = exe_dir_ / L"sample_gifs";
    std::error_code ec;
    if (!std::filesystem::exists(sample_dir, ec) || !std::filesystem::is_directory(sample_dir, ec)) {
        return;
    }
    // Only seed sample GIFs if target folder has no .gif files yet
    core::GifPicker probe;
    probe.SetFolder(resolved_gif_folder_);
    if (probe.Count() > 0) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(sample_dir, ec)) {
        if (entry.is_regular_file(ec)) {
            const auto ext = entry.path().extension().native();
            const bool is_gif = ext.size() == 4 && ext[0] == L'.' &&
                                (ext[1] == L'g' || ext[1] == L'G') &&
                                (ext[2] == L'i' || ext[2] == L'I') &&
                                (ext[3] == L'f' || ext[3] == L'F');
            if (is_gif) {
                const auto dst = resolved_gif_folder_ / entry.path().filename();
                std::filesystem::copy_file(entry.path(), dst,
                                           std::filesystem::copy_options::skip_existing, ec);
            }
        }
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
    cfg_ = persisted_cfg_;
    core::ApplyCliOverrides(cfg_, cli_opts_);
    if (!cfg_.debug_log_path.empty()) {
        SetDebugLogPath(cfg_.debug_log_path);
    }
    resolved_gif_folder_ = ResolveGifFolderPath(cfg_.gif_folder);
    std::error_code ec;
    std::filesystem::create_directories(resolved_gif_folder_, ec);
    picker_.SetFolder(resolved_gif_folder_);
    UpdateTrayTooltip();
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
}

void TrayApp::OnToggleEnabled() {
    cfg_.enabled = !cfg_.enabled;
    persisted_cfg_.enabled = cfg_.enabled;
    SaveCurrentConfig();
    if (!cfg_.enabled) {
        for (const auto& kv : active_overlays_) {
            UntrackOverlay(kv.second);
        }
        active_overlays_.clear();
        UpdateWatchdogTimer();
    }
    UpdateTrayTooltip();
}

void TrayApp::OnSetDetectionMode(core::DetectionMode mode) {
    cfg_.detection_mode = mode;
    persisted_cfg_.detection_mode = mode;
    cli_opts_.has_mode = false;
    SaveCurrentConfig();
}

void TrayApp::OnToggleAutoStart() {
    SetAutoStartEnabled(!IsAutoStartEnabled());
}

void TrayApp::OnSelectGifFolder() {
    auto picked = PickFolderDialog(hwnd_, resolved_gif_folder_.wstring());
    if (!picked.has_value() || picked->empty()) {
        return;
    }
    resolved_gif_folder_ = std::filesystem::path(*picked);
    const std::string utf8_folder = WideToUtf8(resolved_gif_folder_.wstring());
    cfg_.gif_folder = utf8_folder;
    persisted_cfg_.gif_folder = utf8_folder;
    cli_opts_.has_gif_folder = false;
    picker_.SetFolder(resolved_gif_folder_);
    SaveCurrentConfig();
    UpdateTrayTooltip();
}

void TrayApp::OnOpenGifFolder() {
    std::error_code ec;
    std::filesystem::create_directories(resolved_gif_folder_, ec);
    ShellExecuteW(nullptr, L"open", resolved_gif_folder_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void TrayApp::OnEditConfig() {
    if (!std::filesystem::exists(config_path_)) {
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
    if (active_overlays_.count(ev.key) != 0) {
        return true;
    }
    for (const auto& kv : active_overlays_) {
        const auto& existing = kv.second;
        if (ev.dialog_hwnd && existing.dialog_hwnd == ev.dialog_hwnd) {
            return true;
        }
        if (ev.target_hwnd && existing.target_hwnd == ev.target_hwnd &&
            (existing.dialog_hwnd == ev.target_hwnd || ev.dialog_hwnd == existing.target_hwnd)) {
            return true;
        }
        if (ev.pid != 0 && existing.pid == ev.pid &&
            RectOverlapRatio(existing.dialog_rect, ev.candidate.rect) > 0.80) {
            return true;
        }
    }
    return false;
}

void TrayApp::OnDialogOpened(std::unique_ptr<DetectedDialogEvent> ev) {
    if (!ev) return;
    if (!cfg_.enabled && !ev->is_explicit_test) return;
    if (active_overlays_.size() >= kMaxActiveOverlays) return;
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

    const core::Rect work_area = GetMonitorWorkAreaForRect(ev->candidate.rect);
    core::PlacementOptions popt;
    popt.preferred_side = cfg_.preferred_side;
    popt.gap_px = cfg_.gap_px;
    popt.min_size_px = cfg_.min_gif_size_px;
    popt.max_size_px = cfg_.max_gif_size_px;
    popt.match_dialog_height = cfg_.match_dialog_height;

    core::PlacementResult placement;
    core::AnimatedGif anim;
    bool loaded_ok = false;

    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto gif_path = picker_.NextGif();
        if (!gif_path.has_value()) {
            UpdateTrayTooltip();
            return;
        }
        const bool ok = LoadGifWithWicSized(
            gif_path->wstring(),
            [&](int nat_w, int nat_h, int& tw, int& th) {
                placement = core::ComputeOverlayPlacement(
                    ev->candidate.rect, work_area, nat_w, nat_h, ev->candidate.dpi_scale, popt);
                tw = placement.rect.width();
                th = placement.rect.height();
            },
            anim);
        if (ok) {
            loaded_ok = true;
            break;
        }
    }

    if (!loaded_ok) {
        return;
    }

    if (ev->is_in_window_uia) {
        if (!watcher_.AddTrackedUiaDialog(ev->key, ev->target_hwnd, ev->uia_element,
                                          ev->candidate.rect, ev->candidate.dpi_scale)) {
            return;
        }
    }

    auto overlay = std::make_unique<GifOverlayWindow>();
    if (!overlay->CreateAndShow(instance_, std::move(anim), placement.rect, ev->target_hwnd)) {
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
    entry.dialog_rect = ev->candidate.rect;
    entry.overlay = std::move(overlay);
    active_overlays_[ev->key] = std::move(entry);

    UpdateWatchdogTimer();
    UpdateTrayTooltip();
}

void TrayApp::OnDialogUpdated(std::unique_ptr<DialogUpdateEvent> ev) {
    if (!ev) return;
    auto it = active_overlays_.find(ev->key);
    if (it == active_overlays_.end()) return;
    if (ev->rect.empty()) return;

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
