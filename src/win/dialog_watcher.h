#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

#include "core/dialog_classifier.h"

struct IUIAutomationElement;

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
    bool is_explicit_test = false;
    std::shared_ptr<IUIAutomationElement> uia_element;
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
    static constexpr UINT_PTR kInspectCoalesceTimerId = 101;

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

    // Called by TrayApp when an in-window UIA dialog is accepted/closed so only
    // active overlays are polled on the UIA background thread.
    bool AddTrackedUiaDialog(uint64_t key,
                             HWND target_hwnd,
                             const std::shared_ptr<IUIAutomationElement>& element,
                             const core::Rect& initial_rect,
                             double dpi_scale);
    void RemoveTrackedUiaDialog(uint64_t key);

    // Watch/unwatch a specific thread inside our own process (used for "Test GIF...").
    void WatchOwnProcessThread(DWORD thread_id);
    void UnwatchOwnProcessThread();

    // Explicitly inspect a known HWND (e.g., for the tray menu's "Test GIF..." dialog).
    void InspectExplicitHwnd(HWND hwnd);

    // Called from controller timer WM_TIMER to process debounced Win32 inspections.
    void ProcessCoalescedInspections();

private:
    struct UiaSharedState;

    static void CALLBACK WinEventProc(HWINEVENTHOOK hook,
                                      DWORD event,
                                      HWND hwnd,
                                      LONG id_object,
                                      LONG id_child,
                                      DWORD event_thread,
                                      DWORD event_time);
    void HandleWinEvent(DWORD event, HWND hwnd, LONG id_object, LONG id_child);

    void ScheduleHwndInspect(HWND hwnd, bool from_dialog_start);
    void InspectAndPostHwnd(HWND hwnd, bool from_dialog_start, bool is_explicit_test = false);

    static DWORD WINAPI UiaThreadProc(LPVOID param);
    static void RunUiaLoop(std::shared_ptr<UiaSharedState> state);

    static DialogWatcher* instance_;

    HWND controller_hwnd_ = nullptr;
    std::vector<HWINEVENTHOOK> hooks_;
    HWINEVENTHOOK own_thread_hook_ = nullptr;
    std::unordered_set<HWND> tracked_hwnds_;

    struct PendingInspect {
        HWND hwnd = nullptr;
        bool from_dialog_start = false;
        ULONGLONG due_tick = 0;
    };
    std::vector<PendingInspect> pending_inspects_;

    std::shared_ptr<UiaSharedState> uia_state_;
    HANDLE uia_thread_ = nullptr;
};

}  // namespace win
