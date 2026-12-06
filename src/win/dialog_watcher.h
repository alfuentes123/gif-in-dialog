#pragma once

#include <windows.h>

#include <cstdint>
#include <unordered_set>
#include <vector>

#include "core/dialog_classifier.h"

namespace win {

constexpr UINT WM_APP_DIALOG_OPENED = WM_APP + 10;      // LPARAM = DetectedDialogEvent*
constexpr UINT WM_APP_DIALOG_UPDATED = WM_APP + 11;     // LPARAM = DialogUpdateEvent*
constexpr UINT WM_APP_DIALOG_CLOSED = WM_APP + 12;      // LPARAM = DialogClosedEvent*
constexpr UINT WM_APP_FOREGROUND_CHANGED = WM_APP + 13; // WPARAM = HWND foreground

struct DetectedDialogEvent {
    uint64_t key = 0;
    HWND target_hwnd = nullptr;   // HWND to sync Z-order against (or dialog HWND itself)
    HWND dialog_hwnd = nullptr;   // Non-null only for standalone HWND dialogs
    DWORD pid = 0;
    bool is_in_window_uia = false;
    core::DialogCandidate candidate;
};

struct DialogUpdateEvent {
    uint64_t key = 0;
    HWND target_hwnd = nullptr;
    core::Rect rect;
    double dpi_scale = 1.0;
};

struct DialogClosedEvent {
    uint64_t key = 0;
    HWND dialog_hwnd = nullptr;
};

class DialogWatcher {
public:
    DialogWatcher() = default;
    ~DialogWatcher();

    DialogWatcher(const DialogWatcher&) = delete;
    DialogWatcher& operator=(const DialogWatcher&) = delete;

    bool Start(HWND controller_hwnd);
    void Stop();

    // Called by TrayApp when tracking starts/stops for an HWND so Win32
    // LOCATIONCHANGE and DESTROY/HIDE filtering stays O(1).
    void AddTrackedHwnd(HWND hwnd);
    void RemoveTrackedHwnd(HWND hwnd);

    // Explicitly inspect a known HWND (e.g., for the tray menu's "Test GIF..." dialog).
    void InspectExplicitHwnd(HWND hwnd);

    // Called from controller timer WM_TIMER to process debounced Win32 inspections.
    void ProcessCoalescedInspections();

private:
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook,
                                      DWORD event,
                                      HWND hwnd,
                                      LONG id_object,
                                      LONG id_child,
                                      DWORD event_thread,
                                      DWORD event_time);
    void HandleWinEvent(DWORD event, HWND hwnd, LONG id_object, LONG id_child);

    void ScheduleHwndInspect(HWND hwnd, bool from_dialog_start);
    void InspectAndPostHwnd(HWND hwnd, bool from_dialog_start);

    static DWORD WINAPI UiaThreadProc(LPVOID param);
    void RunUiaLoop();

    static DialogWatcher* instance_;

    HWND controller_hwnd_ = nullptr;
    std::vector<HWINEVENTHOOK> hooks_;
    std::unordered_set<HWND> tracked_hwnds_;

    struct PendingInspect {
        HWND hwnd = nullptr;
        bool from_dialog_start = false;
        ULONGLONG due_tick = 0;
    };
    std::vector<PendingInspect> pending_inspects_;
    static constexpr UINT_PTR kInspectCoalesceTimerId = 101;

    HANDLE uia_thread_ = nullptr;
    HANDLE uia_wake_event_ = nullptr;
    HANDLE uia_stop_event_ = nullptr;
};

}  // namespace win
