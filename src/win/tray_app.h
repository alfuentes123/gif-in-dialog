#pragma once

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

#include "core/config.h"
#include "core/gif_picker.h"
#include "win/dialog_watcher.h"
#include "win/gif_overlay.h"

namespace win {

class TrayApp {
public:
    TrayApp(HINSTANCE instance, core::CliOptions cli_opts);
    ~TrayApp();

    TrayApp(const TrayApp&) = delete;
    TrayApp& operator=(const TrayApp&) = delete;

    bool Initialize();
    int RunMessageLoop();

private:
    struct ActiveOverlay {
        uint64_t key = 0;
        HWND target_hwnd = nullptr;
        HWND dialog_hwnd = nullptr;
        DWORD pid = 0;
        bool is_in_window_uia = false;
        core::Rect dialog_rect;
        std::unique_ptr<GifOverlayWindow> overlay;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void InitPathsAndConfig();
    void BootstrapSampleGifs();
    void ReloadConfigAndGifs();
    void SaveCurrentConfig();

    bool AddTrayIcon();
    void UpdateTrayTooltip();
    void RemoveTrayIcon();
    void ShowContextMenu();

    void TriggerTestDialog();
    void OnSelectGifFolder();
    void OnOpenGifFolder();
    void OnEditConfig();
    void OnToggleEnabled();
    void OnSetDetectionMode(core::DetectionMode mode);
    void OnToggleAutoStart();

    void OnDialogOpened(std::unique_ptr<DetectedDialogEvent> ev);
    void OnDialogUpdated(std::unique_ptr<DialogUpdateEvent> ev);
    void OnDialogClosed(std::unique_ptr<DialogClosedEvent> ev);
    void OnForegroundChanged();
    void RunWatchdog();
    void UpdateWatchdogTimer();
    void UntrackOverlay(const ActiveOverlay& ov);
    static void DrainQueuedEvents(HWND hwnd);

    bool IsDuplicateCandidate(const DetectedDialogEvent& ev) const;
    std::filesystem::path ResolveGifFolderPath(const std::string& raw) const;

    static DWORD WINAPI TestDialogThreadProc(LPVOID param);

    static constexpr UINT WM_APP_TRAY_ICON = WM_APP + 1;
    static constexpr UINT WM_APP_TEST_FINISHED = WM_APP + 20;
    static constexpr UINT_PTR kWatchdogTimerId = 201;
    static constexpr UINT_PTR kTestFindTimerId = 202;
    static constexpr size_t kMaxActiveOverlays = 4;

    HINSTANCE instance_ = nullptr;
    core::CliOptions cli_opts_;
    core::AppConfig persisted_cfg_;
    core::AppConfig cfg_;
    core::GifPicker picker_;
    DialogWatcher watcher_;

    std::filesystem::path exe_dir_;
    std::filesystem::path config_path_;
    std::filesystem::path resolved_gif_folder_;

    HWND hwnd_ = nullptr;
    HICON tray_icon_ = nullptr;
    bool owns_tray_icon_ = false;
    UINT wm_taskbar_created_ = 0;
    bool tray_added_ = false;

    std::unordered_map<uint64_t, ActiveOverlay> active_overlays_;

    HWND test_dialog_hwnd_ = nullptr;
    bool test_dialog_running_ = false;
    int test_find_attempts_ = 0;
};

}  // namespace win
