#include "win/dialog_watcher.h"

#include <oleauto.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "win/win_utils.h"

#ifndef UIA_IsDialogPropertyId
#define UIA_IsDialogPropertyId (30174)
#endif

#ifndef BS_SPLITBUTTON
#define BS_SPLITBUTTON 0x0000000CL
#define BS_DEFSPLITBUTTON 0x0000000DL
#define BS_COMMANDLINK 0x0000000EL
#define BS_DEFCOMMANDLINK 0x0000000FL
#endif

namespace win {

namespace {

uint64_t HwndKey(HWND hwnd) {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd));
}

uint64_t HashRuntimeId(const int* data, size_t count) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t v = static_cast<uint32_t>(data[i]);
        h ^= (v & 0xFFU);
        h *= 1099511628211ULL;
        h ^= ((v >> 8) & 0xFFU);
        h *= 1099511628211ULL;
        h ^= ((v >> 16) & 0xFFU);
        h *= 1099511628211ULL;
        h ^= ((v >> 24) & 0xFFU);
        h *= 1099511628211ULL;
    }
    // High bit distinguishes hashed UIA RuntimeId keys from HWND pointer keys
    return h | (1ULL << 63);
}

struct ChildStats {
    int button_count = 0;
    std::vector<std::string> button_labels;
    bool has_dui_view = false;
    bool has_shell_def_view = false;
    bool has_combo_or_toolbar = false;
    bool has_tab_control = false;
    bool has_direct_ui = false;
    int edit_count = 0;
    bool has_multiline_edit = false;

    bool IsFilePicker() const {
        return has_dui_view || (has_shell_def_view && has_combo_or_toolbar);
    }
};

BOOL CALLBACK EnumChildProc(HWND child, LPARAM lp) {
    auto* stats = reinterpret_cast<ChildStats*>(lp);
    if (!IsWindowVisible(child)) {
        return TRUE;
    }
    const std::string cls = GetWindowClassUtf8(child);
    const LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);

    if (cls == "Button") {
        const LONG_PTR type = style & BS_TYPEMASK;
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON ||
            type == BS_SPLITBUTTON || type == BS_DEFSPLITBUTTON ||
            type == BS_COMMANDLINK || type == BS_DEFCOMMANDLINK) {
            ++stats->button_count;
            std::string text = GetWindowTitleUtf8(child);
            if (!text.empty() && stats->button_labels.size() < 12) {
                stats->button_labels.push_back(std::move(text));
            }
        }
    } else if (cls == "DUIViewWndClassName") {
        stats->has_dui_view = true;
    } else if (cls == "SHELLDLL_DefView") {
        stats->has_shell_def_view = true;
    } else if (cls == "ComboBoxEx32" || cls == "ComboBox" || cls == "ToolbarWindow32") {
        stats->has_combo_or_toolbar = true;
    } else if (cls == "SysTabControl32") {
        stats->has_tab_control = true;
    } else if (cls == "DirectUIHWND") {
        stats->has_direct_ui = true;
    } else if (cls == "Edit" || cls.find("RichEdit") != std::string::npos) {
        ++stats->edit_count;
        if ((style & ES_MULTILINE) != 0 && (style & ES_READONLY) == 0) {
            stats->has_multiline_edit = true;
        }
    }
    return TRUE;
}

bool QuickPreFilterHwnd(HWND hwnd, bool from_dialog_start) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
        return false;
    }
    // Only inspect top-level windows
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) {
        return false;
    }
    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TOOLWINDOW) != 0) {
        return false;
    }
    if (IsIconic(hwnd) || IsZoomed(hwnd) || IsWindowCloaked(hwnd)) {
        return false;
    }
    if (from_dialog_start) {
        return true;
    }
    const std::string cls = GetWindowClassUtf8(hwnd);
    if (cls == "#32770") {
        return true;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return true;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_POPUP) != 0 || (style & DS_MODALFRAME) != 0 || (ex_style & WS_EX_DLGMODALFRAME) != 0) {
        return true;
    }
    return false;
}

// Tracked in-window UIA dialogs (like Win11 Notepad ContentDialog) polled ONLY while active
struct TrackedUiaDialog {
    uint64_t key = 0;
    HWND target_hwnd = nullptr;
    IUIAutomationElement* element = nullptr;  // AddRef'd
    core::Rect last_rect;
    double dpi_scale = 1.0;
};

std::string BstrToUtf8(BSTR bstr) {
    if (!bstr) return {};
    const UINT len = SysStringLen(bstr);
    if (len == 0) return {};
    return WideToUtf8(std::wstring(bstr, len));
}

bool IsChromeCaptionButtonName(const std::string& s) {
    return s == "Minimize" || s == "Maximize" || s == "Restore" || s == "System";
}

bool IsTitleBarCaptionAutomationId(const std::string& aid) {
    return aid == "Minimize" || aid == "Maximize" || aid == "Restore" ||
           aid == "Minimize-Restore" || aid == "SystemMenuBar" ||
           aid == "TitleBarMinButton" || aid == "TitleBarMaxButton" ||
           aid == "TitleBarCloseButton" || aid == "PART_Close";
}

bool GetUiaBoolProperty(IUIAutomationElement* el, PROPERTYID prop_id, bool try_cached) {
    if (!el) return false;
    VARIANT v;
    VariantInit(&v);
    if (try_cached && SUCCEEDED(el->GetCachedPropertyValue(prop_id, &v)) && v.vt == VT_BOOL) {
        const bool res = (v.boolVal == VARIANT_TRUE);
        VariantClear(&v);
        return res;
    }
    VariantClear(&v);
    if (SUCCEEDED(el->GetCurrentPropertyValue(prop_id, &v)) && v.vt == VT_BOOL) {
        const bool res = (v.boolVal == VARIANT_TRUE);
        VariantClear(&v);
        return res;
    }
    VariantClear(&v);
    return false;
}

uint64_t ExtractSafeArrayRuntimeKey(SAFEARRAY* psa) {
    if (!psa) return 0;
    int* data = nullptr;
    LONG lb = 0, ub = -1;
    SafeArrayGetLBound(psa, 1, &lb);
    SafeArrayGetUBound(psa, 1, &ub);
    uint64_t key = 0;
    if (ub >= lb && SUCCEEDED(SafeArrayAccessData(psa, reinterpret_cast<void**>(&data)))) {
        key = HashRuntimeId(data, static_cast<size_t>(ub - lb + 1));
        SafeArrayUnaccessData(psa);
    }
    return key;
}

uint64_t GetUiaRuntimeKey(IUIAutomationElement* el) {
    if (!el) return 0;
    uint64_t key = 0;
    VARIANT v_rtid;
    VariantInit(&v_rtid);
    if (SUCCEEDED(el->GetCachedPropertyValue(UIA_RuntimeIdPropertyId, &v_rtid)) &&
        (v_rtid.vt == (VT_ARRAY | VT_I4)) && v_rtid.parray) {
        key = ExtractSafeArrayRuntimeKey(v_rtid.parray);
    }
    VariantClear(&v_rtid);
    if (key == 0) {
        SAFEARRAY* psa = nullptr;
        if (SUCCEEDED(el->GetRuntimeId(&psa)) && psa) {
            key = ExtractSafeArrayRuntimeKey(psa);
            SafeArrayDestroy(psa);
        }
    }
    if (key == 0) {
        key = (reinterpret_cast<uint64_t>(el)) | (1ULL << 63);
    }
    return key;
}

void CollectDialogControlsFiltered(IUIAutomation* uia,
                                   IUIAutomationElement* root_el,
                                   std::vector<std::string>& out_buttons,
                                   bool& out_has_tab) {
    out_buttons.clear();
    out_has_tab = false;
    if (!uia || !root_el) return;

    IUIAutomationTreeWalker* walker = nullptr;
    if (FAILED(uia->get_ControlViewWalker(&walker)) || !walker) {
        return;
    }

    struct StackItem {
        IUIAutomationElement* el = nullptr;
        int depth = 0;
    };
    std::vector<StackItem> stack;
    stack.reserve(32);

    auto push_children = [&](IUIAutomationElement* parent, int next_depth) {
        std::vector<IUIAutomationElement*> children;
        IUIAutomationElement* child = nullptr;
        if (SUCCEEDED(walker->GetFirstChildElement(parent, &child)) && child) {
            while (child) {
                children.push_back(child);
                if (children.size() >= 32) {
                    break;
                }
                IUIAutomationElement* next = nullptr;
                if (FAILED(walker->GetNextSiblingElement(child, &next))) {
                    next = nullptr;
                }
                child = next;
            }
        }
        // Push in reverse so DFS visits children in natural left-to-right order
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            stack.push_back({*it, next_depth});
        }
    };

    push_children(root_el, 1);

    int visited = 0;
    constexpr int kMaxVisitedNodes = 160;
    constexpr int kMaxDepth = 6;

    while (!stack.empty()) {
        StackItem cur = stack.back();
        stack.pop_back();

        if (!cur.el) continue;
        ++visited;

        if (visited > kMaxVisitedNodes || (out_buttons.size() >= 10 && out_has_tab)) {
            cur.el->Release();
            continue;
        }

        CONTROLTYPEID ct = 0;
        cur.el->get_CurrentControlType(&ct);

        // Skip non-client TitleBar, MenuBar, and embedded web Document subtrees
        if (ct == UIA_TitleBarControlTypeId || ct == UIA_MenuBarControlTypeId ||
            ct == UIA_DocumentControlTypeId) {
            cur.el->Release();
            continue;
        }

        if (ct == UIA_TabControlTypeId) {
            out_has_tab = true;
        } else if (ct == UIA_ButtonControlTypeId && out_buttons.size() < 12) {
            BSTR baid = nullptr;
            cur.el->get_CurrentAutomationId(&baid);
            const std::string aid = BstrToUtf8(baid);
            if (baid) SysFreeString(baid);

            if (!IsTitleBarCaptionAutomationId(aid)) {
                BSTR bname = nullptr;
                cur.el->get_CurrentName(&bname);
                std::string btxt = BstrToUtf8(bname);
                if (bname) SysFreeString(bname);

                if (!btxt.empty() && !IsChromeCaptionButtonName(btxt)) {
                    out_buttons.push_back(std::move(btxt));
                }
            }
        }

        if (cur.depth < kMaxDepth) {
            push_children(cur.el, cur.depth + 1);
        }
        cur.el->Release();
    }

    walker->Release();
}

}  // namespace

struct UiaSharedState {
    CRITICAL_SECTION cs;
    bool cs_init = false;
    std::atomic<bool> stopping{false};
    HWND controller_hwnd = nullptr;
    HANDLE wake_event = nullptr;
    HANDLE stop_event = nullptr;
    DWORD self_pid = 0;
    std::atomic<bool> has_is_dialog_prop{false};
    IUIAutomation* uia = nullptr;  // Guarded by cs
    std::vector<TrackedUiaDialog> in_window_dialogs;

    IUIAutomation* AcquireUia() {
        if (!cs_init || stopping.load(std::memory_order_acquire)) {
            return nullptr;
        }
        EnterCriticalSection(&cs);
        IUIAutomation* ptr = (!stopping.load(std::memory_order_acquire) && uia) ? uia : nullptr;
        if (ptr) {
            ptr->AddRef();
        }
        LeaveCriticalSection(&cs);
        return ptr;
    }

    bool Init(HWND ctrl) {
        if (!cs_init) {
            InitializeCriticalSection(&cs);
            cs_init = true;
        }
        controller_hwnd = ctrl;
        self_pid = GetCurrentProcessId();
        wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return wake_event != nullptr && stop_event != nullptr;
    }

    void ClearDialogs() {
        if (!cs_init) return;
        EnterCriticalSection(&cs);
        for (auto& d : in_window_dialogs) {
            if (d.element) {
                d.element->Release();
                d.element = nullptr;
            }
        }
        in_window_dialogs.clear();
        LeaveCriticalSection(&cs);
    }

    ~UiaSharedState() {
        ClearDialogs();
        if (wake_event) {
            CloseHandle(wake_event);
            wake_event = nullptr;
        }
        if (stop_event) {
            CloseHandle(stop_event);
            stop_event = nullptr;
        }
        if (cs_init) {
            DeleteCriticalSection(&cs);
            cs_init = false;
        }
    }
};

namespace {

class UiaWindowOpenedHandler final : public IUIAutomationEventHandler {
public:
    explicit UiaWindowOpenedHandler(std::shared_ptr<UiaSharedState> state)
        : state_(std::move(state)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IUIAutomationEventHandler)) {
            *ppv = static_cast<IUIAutomationEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG r = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (r == 0) {
            delete this;
        }
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE HandleAutomationEvent(IUIAutomationElement* sender,
                                                    EVENTID event_id) override {
        if (!sender || event_id != UIA_Window_WindowOpenedEventId ||
            !state_ || state_->stopping.load(std::memory_order_acquire)) {
            return S_OK;
        }
        struct UiaRefGuard {
            IUIAutomation* ptr = nullptr;
            ~UiaRefGuard() {
                if (ptr) ptr->Release();
            }
        } local_uia{state_->AcquireUia()};
        if (!local_uia.ptr) {
            return S_OK;
        }

        int pid_int = 0;
        if (FAILED(sender->get_CachedProcessId(&pid_int)) || pid_int <= 0) {
            sender->get_CurrentProcessId(&pid_int);
        }
        const DWORD pid = static_cast<DWORD>(pid_int);
        if (pid == 0 || pid == state_->self_pid) {
            return S_OK;
        }

        RECT rc{};
        if (FAILED(sender->get_CachedBoundingRectangle(&rc))) {
            sender->get_CurrentBoundingRectangle(&rc);
        }
        const core::Rect rect{rc.left, rc.top, rc.right, rc.bottom};
        if (rect.empty() || rect.width() < 100 || rect.height() < 50) {
            return S_OK;
        }

        UIA_HWND uia_hwnd_pre = nullptr;
        if (FAILED(sender->get_CachedNativeWindowHandle(&uia_hwnd_pre))) {
            sender->get_CurrentNativeWindowHandle(&uia_hwnd_pre);
        }
        HWND native_hwnd_pre = reinterpret_cast<HWND>(uia_hwnd_pre);
        HWND root_hwnd_pre = native_hwnd_pre ? GetAncestor(native_hwnd_pre, GA_ROOT) : nullptr;
        if (!root_hwnd_pre && native_hwnd_pre) root_hwnd_pre = native_hwnd_pre;
        const double pre_scale = GetWindowDpiScale(root_hwnd_pre);
        if (rect.width() / pre_scale > 950.0 || rect.height() / pre_scale > 750.0) {
            return S_OK;
        }

        CONTROLTYPEID ctrl_type = 0;
        if (FAILED(sender->get_CachedControlType(&ctrl_type))) {
            sender->get_CurrentControlType(&ctrl_type);
        }

        const bool is_uia_dialog = state_->has_is_dialog_prop.load(std::memory_order_acquire)
                                       ? GetUiaBoolProperty(sender, UIA_IsDialogPropertyId, true)
                                       : false;
        const bool is_modal = GetUiaBoolProperty(sender, UIA_WindowIsModalPropertyId, true);

        if (!is_uia_dialog && !is_modal &&
            ctrl_type != UIA_WindowControlTypeId &&
            ctrl_type != UIA_PaneControlTypeId &&
            ctrl_type != UIA_CustomControlTypeId) {
            return S_OK;
        }

        BSTR bstr_name = nullptr;
        if (FAILED(sender->get_CachedName(&bstr_name))) {
            sender->get_CurrentName(&bstr_name);
        }
        const std::string title = BstrToUtf8(bstr_name);
        if (bstr_name) SysFreeString(bstr_name);

        BSTR bstr_cls = nullptr;
        if (FAILED(sender->get_CachedClassName(&bstr_cls))) {
            sender->get_CurrentClassName(&bstr_cls);
        }
        const std::string cls = BstrToUtf8(bstr_cls);
        if (bstr_cls) SysFreeString(bstr_cls);

        HWND native_hwnd = native_hwnd_pre;
        HWND root_hwnd = root_hwnd_pre;

        // Determine if this UIA dialog owns its own top-level HWND or lives inside a larger host window
        bool is_in_window = (root_hwnd == nullptr);
        if (!is_in_window && root_hwnd) {
            const core::Rect host_rect = GetVisibleWindowRect(root_hwnd);
            const long long elem_area = static_cast<long long>(rect.width()) * rect.height();
            const long long host_area = static_cast<long long>(host_rect.width()) * host_rect.height();
            if (host_area > 0 && elem_area * 100 < host_area * 65) {
                is_in_window = true;
            }
            // If native_hwnd is a child control inside a larger window
            if (native_hwnd && native_hwnd != root_hwnd) {
                is_in_window = true;
            }
        }

        const uint64_t key = (!is_in_window && root_hwnd) ? HwndKey(root_hwnd) : GetUiaRuntimeKey(sender);

        // Collect child buttons and check for tab control while skipping TitleBar/MenuBar/Document subtrees
        std::vector<std::string> buttons;
        bool has_tab = false;
        CollectDialogControlsFiltered(local_uia.ptr, sender, buttons, has_tab);

        core::DialogCandidate cand;
        cand.class_name = cls;
        cand.title = title;
        cand.process_name = GetProcessBasename(pid);
        cand.rect = (!is_in_window && root_hwnd) ? GetVisibleWindowRect(root_hwnd) : rect;
        if (cand.rect.empty()) cand.rect = rect;
        cand.dpi_scale = GetWindowDpiScale(root_hwnd);
        cand.is_win32_dialog = (cls == "#32770");

        const HWND owner_hwnd = (!is_in_window && root_hwnd) ? GetWindow(root_hwnd, GW_OWNER) : nullptr;
        cand.has_owner = (owner_hwnd != nullptr) || is_in_window;

        bool has_dlg_frame = false;
        if (!is_in_window && root_hwnd) {
            const LONG_PTR style = GetWindowLongPtrW(root_hwnd, GWL_STYLE);
            const LONG_PTR ex = GetWindowLongPtrW(root_hwnd, GWL_EXSTYLE);
            has_dlg_frame = ((style & DS_MODALFRAME) != 0) || ((ex & WS_EX_DLGMODALFRAME) != 0);
            cand.is_modal = is_modal || (owner_hwnd != nullptr && !IsWindowEnabled(owner_hwnd)) || has_dlg_frame;
            cand.is_tool_window = (ex & WS_EX_TOOLWINDOW) != 0;
            cand.is_topmost = (ex & WS_EX_TOPMOST) != 0;
            cand.is_cloaked = IsWindowCloaked(root_hwnd);
            cand.is_minimized_or_maximized = IsIconic(root_hwnd) || IsZoomed(root_hwnd);

            ChildStats stats;
            EnumChildWindows(root_hwnd, EnumChildProc, reinterpret_cast<LPARAM>(&stats));
            cand.has_file_picker_child = stats.IsFilePicker();
            cand.has_tab_control = has_tab || stats.has_tab_control;
            cand.has_multiline_or_many_inputs = stats.has_multiline_edit || stats.edit_count > 2;
            if (buttons.empty() && !stats.button_labels.empty()) {
                buttons = std::move(stats.button_labels);
            }
            cand.button_count = std::max(stats.button_count, static_cast<int>(buttons.size()));
        } else {
            cand.is_modal = is_modal;
            cand.has_tab_control = has_tab;
            cand.button_count = static_cast<int>(buttons.size());
        }

        // Only treat UIA_WindowControlTypeId as a dialog signal when modal, owned, dialog-framed, or in-window
        cand.is_uia_dialog = is_uia_dialog || cand.is_modal ||
                             (is_in_window && ctrl_type == UIA_WindowControlTypeId) ||
                             (cand.has_owner && ctrl_type == UIA_WindowControlTypeId);
        cand.button_labels = std::move(buttons);

        if (state_->stopping.load(std::memory_order_acquire)) {
            return S_OK;
        }

        auto* ev = new DetectedDialogEvent();
        ev->key = key;
        ev->target_hwnd = root_hwnd;
        ev->dialog_hwnd = is_in_window ? nullptr : root_hwnd;
        ev->pid = pid;
        ev->is_in_window_uia = is_in_window;
        if (is_in_window) {
            sender->AddRef();
            ev->uia_element = std::shared_ptr<IUIAutomationElement>(
                sender, [](IUIAutomationElement* el) {
                    if (el) el->Release();
                });
        }
        ev->candidate = std::move(cand);

        if (!PostMessageW(state_->controller_hwnd, WM_APP_DIALOG_OPENED, 0, reinterpret_cast<LPARAM>(ev))) {
            delete ev;
        }
        return S_OK;
    }

private:
    std::shared_ptr<UiaSharedState> state_;
    std::atomic<LONG> ref_count_{1};
};

}  // namespace

DialogWatcher* DialogWatcher::instance_ = nullptr;

DialogWatcher::~DialogWatcher() {
    Stop();
}

bool DialogWatcher::Start(HWND controller_hwnd) {
    Stop();
    controller_hwnd_ = controller_hwnd;
    instance_ = this;

    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    auto add_hook = [&](DWORD ev_min, DWORD ev_max) {
        HWINEVENTHOOK h = SetWinEventHook(ev_min, ev_max, nullptr, WinEventProc, 0, 0, flags);
        if (h) hooks_.push_back(h);
    };

    add_hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
    add_hook(EVENT_SYSTEM_DIALOGSTART, EVENT_SYSTEM_DIALOGEND);
    add_hook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
    add_hook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE);
    add_hook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE);

    if (hooks_.empty()) {
        DebugLog("All SetWinEventHook registrations failed");
        Stop();
        return false;
    }
    if (hooks_.size() < 5) {
        DebugLog("Warning: only " + std::to_string(hooks_.size()) + "/5 WinEvent hooks installed");
    }

    auto state = std::make_shared<UiaSharedState>();
    if (state->Init(controller_hwnd)) {
        auto* thread_arg = new std::shared_ptr<UiaSharedState>(state);
        uia_thread_ = CreateThread(nullptr, 0, UiaThreadProc, thread_arg, 0, nullptr);
        if (uia_thread_) {
            uia_state_ = std::move(state);
        } else {
            delete thread_arg;
        }
    }

    return true;
}

void DialogWatcher::Stop() {
    if (controller_hwnd_ && IsWindow(controller_hwnd_)) {
        KillTimer(controller_hwnd_, kInspectCoalesceTimerId);
    }
    UnwatchOwnProcessThread();
    for (HWINEVENTHOOK h : hooks_) {
        if (h) UnhookWinEvent(h);
    }
    hooks_.clear();
    pending_inspects_.clear();
    tracked_hwnds_.clear();

    if (uia_state_) {
        uia_state_->stopping.store(true, std::memory_order_release);
        if (uia_state_->stop_event) {
            SetEvent(uia_state_->stop_event);
        }
    }
    if (uia_thread_) {
        WaitForSingleObject(uia_thread_, 3000);
        CloseHandle(uia_thread_);
        uia_thread_ = nullptr;
    }
    uia_state_.reset();

    if (instance_ == this) {
        instance_ = nullptr;
    }
    controller_hwnd_ = nullptr;
}

void DialogWatcher::AddTrackedHwnd(HWND hwnd) {
    if (hwnd) tracked_hwnds_.insert(hwnd);
}

void DialogWatcher::RemoveTrackedHwnd(HWND hwnd) {
    if (hwnd) tracked_hwnds_.erase(hwnd);
}

bool DialogWatcher::AddTrackedUiaDialog(uint64_t key,
                                        HWND target_hwnd,
                                        const std::shared_ptr<IUIAutomationElement>& element,
                                        const core::Rect& initial_rect,
                                        double dpi_scale) {
    if (!uia_state_ || !element || uia_state_->stopping.load(std::memory_order_acquire)) {
        return false;
    }
    EnterCriticalSection(&uia_state_->cs);
    for (const auto& existing : uia_state_->in_window_dialogs) {
        if (existing.key == key) {
            LeaveCriticalSection(&uia_state_->cs);
            return true;
        }
    }
    TrackedUiaDialog tracked;
    tracked.key = key;
    tracked.target_hwnd = target_hwnd;
    tracked.element = element.get();
    tracked.element->AddRef();
    tracked.last_rect = initial_rect;
    tracked.dpi_scale = dpi_scale;
    uia_state_->in_window_dialogs.push_back(tracked);
    if (uia_state_->wake_event) {
        SetEvent(uia_state_->wake_event);
    }
    LeaveCriticalSection(&uia_state_->cs);
    return true;
}

void DialogWatcher::RemoveTrackedUiaDialog(uint64_t key) {
    if (!uia_state_) return;
    EnterCriticalSection(&uia_state_->cs);
    for (auto it = uia_state_->in_window_dialogs.begin(); it != uia_state_->in_window_dialogs.end();) {
        if (it->key == key) {
            if (it->element) it->element->Release();
            it = uia_state_->in_window_dialogs.erase(it);
        } else {
            ++it;
        }
    }
    LeaveCriticalSection(&uia_state_->cs);
}

bool DialogWatcher::WatchOwnProcessThread(DWORD thread_id) {
    UnwatchOwnProcessThread();
    if (thread_id == 0) return false;
    own_thread_hook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_LOCATIONCHANGE,
        nullptr, WinEventProc, GetCurrentProcessId(), thread_id, WINEVENT_OUTOFCONTEXT);
    if (!own_thread_hook_) {
        DebugLog("WatchOwnProcessThread SetWinEventHook failed with error " +
                 std::to_string(GetLastError()));
        return false;
    }
    return true;
}

void DialogWatcher::UnwatchOwnProcessThread() {
    if (own_thread_hook_) {
        UnhookWinEvent(own_thread_hook_);
        own_thread_hook_ = nullptr;
    }
}

void DialogWatcher::InspectExplicitHwnd(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    InspectAndPostHwnd(hwnd, true, true);
}

void CALLBACK DialogWatcher::WinEventProc(HWINEVENTHOOK,
                                          DWORD event,
                                          HWND hwnd,
                                          LONG id_object,
                                          LONG id_child,
                                          DWORD,
                                          DWORD) {
    if (instance_) {
        instance_->HandleWinEvent(event, hwnd, id_object, id_child);
    }
}

void DialogWatcher::HandleWinEvent(DWORD event, HWND hwnd, LONG id_object, LONG id_child) {
    if (!controller_hwnd_ || !hwnd) return;

    if (event == EVENT_SYSTEM_FOREGROUND) {
        PostMessageW(controller_hwnd_, WM_APP_FOREGROUND_CHANGED, reinterpret_cast<WPARAM>(hwnd), 0);
        if (QuickPreFilterHwnd(hwnd, false)) {
            ScheduleHwndInspect(hwnd, false);
        }
        return;
    }

    if (event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_SYSTEM_MINIMIZEEND) {
        PostMessageW(controller_hwnd_, WM_APP_FOREGROUND_CHANGED, reinterpret_cast<WPARAM>(hwnd), 0);
        return;
    }

    if (event == EVENT_SYSTEM_DIALOGSTART) {
        if (QuickPreFilterHwnd(hwnd, true)) {
            ScheduleHwndInspect(hwnd, true);
        }
        return;
    }

    if (event == EVENT_SYSTEM_DIALOGEND) {
        if (tracked_hwnds_.count(hwnd) != 0) {
            auto* ev = new DialogClosedEvent{HwndKey(hwnd), hwnd};
            if (!PostMessageW(controller_hwnd_, WM_APP_DIALOG_CLOSED, 0, reinterpret_cast<LPARAM>(ev))) {
                delete ev;
            }
        }
        return;
    }

    // Object events: fast O(1) guard for top-level windows only
    if (id_object != OBJID_WINDOW || id_child != CHILDID_SELF) {
        return;
    }

    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        if (tracked_hwnds_.count(hwnd) != 0) {
            auto* ev = new DialogClosedEvent{HwndKey(hwnd), hwnd};
            if (!PostMessageW(controller_hwnd_, WM_APP_DIALOG_CLOSED, 0, reinterpret_cast<LPARAM>(ev))) {
                delete ev;
            }
        }
        return;
    }

    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (tracked_hwnds_.count(hwnd) != 0) {
            auto* ev = new DialogUpdateEvent();
            ev->key = HwndKey(hwnd);
            ev->target_hwnd = hwnd;
            ev->rect = GetVisibleWindowRect(hwnd);
            ev->dpi_scale = GetWindowDpiScale(hwnd);
            if (!PostMessageW(controller_hwnd_, WM_APP_DIALOG_UPDATED, 0, reinterpret_cast<LPARAM>(ev))) {
                delete ev;
            }
        }
        return;
    }

    if (event == EVENT_OBJECT_SHOW) {
        if (QuickPreFilterHwnd(hwnd, false)) {
            ScheduleHwndInspect(hwnd, false);
        }
    }
}

void DialogWatcher::ScheduleHwndInspect(HWND hwnd, bool from_dialog_start) {
    if (tracked_hwnds_.count(hwnd) != 0) {
        return;
    }
    const ULONGLONG due = GetTickCount64() + 45;
    for (auto& item : pending_inspects_) {
        if (item.hwnd == hwnd) {
            item.from_dialog_start = item.from_dialog_start || from_dialog_start;
            return;
        }
    }
    if (pending_inspects_.size() < 16) {
        pending_inspects_.push_back({hwnd, from_dialog_start, due});
        SetTimer(controller_hwnd_, kInspectCoalesceTimerId, 50, nullptr);
    }
}

void DialogWatcher::ProcessCoalescedInspections() {
    if (!controller_hwnd_) return;
    const ULONGLONG now = GetTickCount64();
    std::vector<PendingInspect> ready;
    std::vector<PendingInspect> remaining;
    for (const auto& item : pending_inspects_) {
        if (now >= item.due_tick) {
            ready.push_back(item);
        } else {
            remaining.push_back(item);
        }
    }
    pending_inspects_ = std::move(remaining);
    if (pending_inspects_.empty()) {
        KillTimer(controller_hwnd_, kInspectCoalesceTimerId);
    } else {
        SetTimer(controller_hwnd_, kInspectCoalesceTimerId, 25, nullptr);
    }

    for (const auto& item : ready) {
        if (tracked_hwnds_.count(item.hwnd) == 0) {
            InspectAndPostHwnd(item.hwnd, item.from_dialog_start);
        }
    }
}

void DialogWatcher::InspectAndPostHwnd(HWND hwnd, bool from_dialog_start, bool is_explicit_test) {
    if (!controller_hwnd_ || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
        return;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const bool is_own_process = (pid == GetCurrentProcessId());

    const std::string cls = GetWindowClassUtf8(hwnd);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    HWND owner = GetWindow(hwnd, GW_OWNER);

    ChildStats stats;
    EnumChildWindows(hwnd, EnumChildProc, reinterpret_cast<LPARAM>(&stats));

    core::DialogCandidate cand;
    cand.class_name = cls;
    cand.title = GetWindowTitleUtf8(hwnd);
    cand.process_name = GetProcessBasename(pid);
    cand.rect = GetVisibleWindowRect(hwnd);
    cand.dpi_scale = GetWindowDpiScale(hwnd);
    cand.is_win32_dialog = (cls == "#32770") || from_dialog_start;
    cand.has_owner = (owner != nullptr);
    cand.is_modal = (owner != nullptr && !IsWindowEnabled(owner)) ||
                    ((style & DS_MODALFRAME) != 0) ||
                    ((ex_style & WS_EX_DLGMODALFRAME) != 0);
    cand.is_tool_window = (ex_style & WS_EX_TOOLWINDOW) != 0;
    cand.is_topmost = (ex_style & WS_EX_TOPMOST) != 0;
    cand.is_cloaked = IsWindowCloaked(hwnd);
    cand.is_minimized_or_maximized = IsIconic(hwnd) || IsZoomed(hwnd);
    cand.has_file_picker_child = stats.IsFilePicker();
    cand.has_tab_control = stats.has_tab_control;
    cand.has_multiline_or_many_inputs = stats.has_multiline_edit || stats.edit_count > 2;
    cand.button_labels = std::move(stats.button_labels);
    cand.button_count = std::max(stats.button_count, static_cast<int>(cand.button_labels.size()));

    auto* ev = new DetectedDialogEvent();
    ev->key = HwndKey(hwnd);
    ev->target_hwnd = hwnd;
    ev->dialog_hwnd = hwnd;
    ev->pid = pid;
    ev->is_in_window_uia = false;
    ev->is_explicit_test = is_explicit_test || is_own_process;
    ev->candidate = std::move(cand);

    if (!PostMessageW(controller_hwnd_, WM_APP_DIALOG_OPENED, 0, reinterpret_cast<LPARAM>(ev))) {
        delete ev;
    }
}

DWORD WINAPI DialogWatcher::UiaThreadProc(LPVOID param) {
    std::unique_ptr<std::shared_ptr<UiaSharedState>> state_holder(
        static_cast<std::shared_ptr<UiaSharedState>*>(param));
    if (state_holder && *state_holder) {
        RunUiaLoop(*state_holder);
    }
    return 0;
}

void DialogWatcher::RunUiaLoop(std::shared_ptr<UiaSharedState> state) {
    if (!state) return;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_init = SUCCEEDED(hr);
    if (!com_init && hr != RPC_E_CHANGED_MODE) {
        DebugLog("UIA CoInitializeEx failed");
        return;
    }

    IUIAutomation* uia = nullptr;
    hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IUIAutomation, reinterpret_cast<void**>(&uia));
    if (FAILED(hr) || !uia) {
        DebugLog("UIA CoCreateInstance(CLSID_CUIAutomation) failed; continuing with Win32 hook only");
        if (com_init) CoUninitialize();
        return;
    }
    EnterCriticalSection(&state->cs);
    state->uia = uia;
    LeaveCriticalSection(&state->cs);

    IUIAutomationElement* root = nullptr;
    IUIAutomationCacheRequest* cache_req = nullptr;
    UiaWindowOpenedHandler* handler = nullptr;

    bool subscribed = false;
    if (!state->stopping.load(std::memory_order_acquire) &&
        SUCCEEDED(uia->GetRootElement(&root)) && root &&
        SUCCEEDED(uia->CreateCacheRequest(&cache_req)) && cache_req) {
        cache_req->AddProperty(UIA_ProcessIdPropertyId);
        cache_req->AddProperty(UIA_ControlTypePropertyId);
        cache_req->AddProperty(UIA_NamePropertyId);
        cache_req->AddProperty(UIA_ClassNamePropertyId);
        cache_req->AddProperty(UIA_BoundingRectanglePropertyId);
        cache_req->AddProperty(UIA_NativeWindowHandlePropertyId);
        cache_req->AddProperty(UIA_WindowIsModalPropertyId);
        cache_req->AddProperty(UIA_RuntimeIdPropertyId);
        if (SUCCEEDED(cache_req->AddProperty(UIA_IsDialogPropertyId))) {
            state->has_is_dialog_prop.store(true, std::memory_order_release);
        }

        handler = new UiaWindowOpenedHandler(state);
        const TreeScope subtree_scope = static_cast<TreeScope>(
            TreeScope_Element | TreeScope_Children | TreeScope_Descendants);
        if (SUCCEEDED(uia->AddAutomationEventHandler(UIA_Window_WindowOpenedEventId, root,
                                                     subtree_scope, cache_req, handler))) {
            subscribed = true;
        }
    }

    if (!subscribed && !state->stopping.load(std::memory_order_acquire)) {
        DebugLog("UIA AddAutomationEventHandler failed; continuing with Win32 hook only");
    }

    HANDLE handles[2] = {state->stop_event, state->wake_event};
    while (!state->stopping.load(std::memory_order_acquire)) {
        bool has_active = false;
        EnterCriticalSection(&state->cs);
        has_active = !state->in_window_dialogs.empty();
        LeaveCriticalSection(&state->cs);

        // Sleep INFINITE (0% CPU) when no in-window UIA dialog is open; poll 80ms only while active.
        const DWORD wait_ms = has_active ? 80 : INFINITE;
        const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, wait_ms);
        if (wait_res == WAIT_OBJECT_0 || state->stopping.load(std::memory_order_acquire)) {
            break;
        }

        // Snapshot current active in-window dialogs
        std::vector<TrackedUiaDialog> snapshot;
        EnterCriticalSection(&state->cs);
        snapshot = state->in_window_dialogs;
        for (auto& s : snapshot) {
            if (s.element) s.element->AddRef();
        }
        LeaveCriticalSection(&state->cs);

        std::vector<uint64_t> closed_keys;
        for (auto& d : snapshot) {
            if (state->stopping.load(std::memory_order_acquire)) {
                if (d.element) d.element->Release();
                continue;
            }
            bool still_alive = false;
            RECT cur_rc{};
            if (d.element) {
                BOOL offscreen = FALSE;
                if (SUCCEEDED(d.element->get_CurrentIsOffscreen(&offscreen)) && !offscreen &&
                    SUCCEEDED(d.element->get_CurrentBoundingRectangle(&cur_rc))) {
                    const core::Rect new_r{cur_rc.left, cur_rc.top, cur_rc.right, cur_rc.bottom};
                    if (!new_r.empty()) {
                        still_alive = true;
                        if (new_r.left != d.last_rect.left || new_r.top != d.last_rect.top ||
                            new_r.right != d.last_rect.right || new_r.bottom != d.last_rect.bottom) {
                            if (!state->stopping.load(std::memory_order_acquire)) {
                                auto* upd = new DialogUpdateEvent();
                                upd->key = d.key;
                                upd->target_hwnd = d.target_hwnd;
                                upd->rect = new_r;
                                upd->dpi_scale = GetWindowDpiScale(d.target_hwnd);
                                if (!PostMessageW(state->controller_hwnd, WM_APP_DIALOG_UPDATED, 0,
                                                  reinterpret_cast<LPARAM>(upd))) {
                                    delete upd;
                                }
                            }
                            EnterCriticalSection(&state->cs);
                            for (auto& live : state->in_window_dialogs) {
                                if (live.key == d.key) {
                                    live.last_rect = new_r;
                                    break;
                                }
                            }
                            LeaveCriticalSection(&state->cs);
                        }
                    }
                }
            }
            if (!still_alive) {
                closed_keys.push_back(d.key);
            }
            if (d.element) {
                d.element->Release();
            }
        }

        if (!closed_keys.empty() && !state->stopping.load(std::memory_order_acquire)) {
            EnterCriticalSection(&state->cs);
            for (uint64_t ck : closed_keys) {
                for (auto it = state->in_window_dialogs.begin(); it != state->in_window_dialogs.end();) {
                    if (it->key == ck) {
                        if (it->element) it->element->Release();
                        it = state->in_window_dialogs.erase(it);
                    } else {
                        ++it;
                    }
                }
                if (!state->stopping.load(std::memory_order_acquire)) {
                    auto* closed = new DialogClosedEvent{ck, nullptr};
                    if (!PostMessageW(state->controller_hwnd, WM_APP_DIALOG_CLOSED, 0,
                                      reinterpret_cast<LPARAM>(closed))) {
                        delete closed;
                    }
                }
            }
            LeaveCriticalSection(&state->cs);
        }
    }

    state->stopping.store(true, std::memory_order_release);
    if (subscribed && root && handler) {
        uia->RemoveAutomationEventHandler(UIA_Window_WindowOpenedEventId, root, handler);
    }
    EnterCriticalSection(&state->cs);
    state->uia = nullptr;
    LeaveCriticalSection(&state->cs);
    state->ClearDialogs();
    if (handler) handler->Release();
    if (cache_req) cache_req->Release();
    if (root) root->Release();
    uia->Release();

    if (com_init) CoUninitialize();
}

}  // namespace win
