#include "win/win_utils.h"

#include <dwmapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace win {

namespace {

std::mutex g_log_mutex;
std::string g_debug_log_path;

std::wstring QuotePath(const std::wstring& p) {
    return L"\"" + p + L"\"";
}

std::wstring TrimWide(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'\t' || s[start] == L'\r' || s[start] == L'\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == L' ' || s[end - 1] == L'\t' || s[end - 1] == L'\r' || s[end - 1] == L'\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

}  // namespace

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &wide[0], needed);
    return wide;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        &utf8[0], needed, nullptr, nullptr);
    return utf8;
}

void EnablePerMonitorDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<SetDpiCtxFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
        if (fn) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (DPI_AWARENESS_CONTEXT)-4
            if (fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) {
                return;
            }
            // Fallback: DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE = (DPI_AWARENESS_CONTEXT)-3
            fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-3)));
            return;
        }
    }
    SetProcessDPIAware();
}

double GetWindowDpiScale(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 && hwnd) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn) {
            const UINT dpi = fn(hwnd);
            if (dpi >= 48 && dpi <= 480) {
                return static_cast<double>(dpi) / 96.0;
            }
        }
    }
    HDC hdc = GetDC(nullptr);
    int dpi_x = 96;
    if (hdc) {
        dpi_x = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(nullptr, hdc);
    }
    return dpi_x > 0 ? static_cast<double>(dpi_x) / 96.0 : 1.0;
}

core::Rect GetVisibleWindowRect(HWND hwnd) {
    if (!hwnd) return {};
    RECT r{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        if (r.right > r.left && r.bottom > r.top) {
            return {r.left, r.top, r.right, r.bottom};
        }
    }
    if (GetWindowRect(hwnd, &r)) {
        return {r.left, r.top, r.right, r.bottom};
    }
    return {};
}

bool IsWindowCloaked(HWND hwnd) {
    if (!hwnd) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

core::Rect GetMonitorWorkAreaForRect(const core::Rect& rect) {
    RECT r{rect.left, rect.top, rect.right, rect.bottom};
    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    }
    RECT primary{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &primary, 0);
    return {primary.left, primary.top, primary.right, primary.bottom};
}

std::filesystem::path GetExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return std::filesystem::path(buf);
        }
        buf.resize(buf.size() * 2);
    }
}

std::filesystem::path GetExecutableDir() {
    const auto p = GetExecutablePath();
    if (!p.empty()) {
        return p.parent_path();
    }
    std::error_code ec;
    return std::filesystem::current_path(ec);
}

std::string GetWindowClassUtf8(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t buf[256]{};
    const int len = GetClassNameW(hwnd, buf, 256);
    if (len <= 0) return {};
    return WideToUtf8(std::wstring(buf, static_cast<size_t>(len)));
}

std::string GetWindowTitleUtf8(HWND hwnd) {
    if (!hwnd) return {};
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, &buf[0], static_cast<int>(buf.size()));
    if (copied <= 0) return {};
    buf.resize(static_cast<size_t>(copied));
    return WideToUtf8(buf);
}

std::string GetProcessBasename(DWORD pid) {
    if (pid == 0) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};

    std::wstring buf(MAX_PATH, L'\0');
    DWORD size = static_cast<DWORD>(buf.size());
    std::string out;
    if (QueryFullProcessImageNameW(proc, 0, &buf[0], &size) && size > 0) {
        buf.resize(size);
        std::filesystem::path p(buf);
        out = WideToUtf8(p.filename().wstring());
        for (char& ch : out) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
    }
    CloseHandle(proc);
    return out;
}

bool IsDirectoryWritable(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) {
        return false;
    }
    const auto probe = dir / ".gif_in_dialog_write_probe";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}

namespace {
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"GifInDialog";
}  // namespace

bool IsAutoStartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS st = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr, &bytes);
    if (st != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || bytes <= sizeof(wchar_t)) {
        RegCloseKey(key);
        return false;
    }

    std::vector<wchar_t> buf((bytes / sizeof(wchar_t)) + 1, L'\0');
    st = RegQueryValueExW(key, kRunValueName, nullptr, &type,
                          reinterpret_cast<LPBYTE>(buf.data()), &bytes);
    RegCloseKey(key);
    if (st != ERROR_SUCCESS) {
        return false;
    }

    const std::wstring stored = TrimWide(std::wstring(buf.data()));
    const std::wstring exe_path = GetExecutablePath().wstring();
    if (exe_path.empty()) {
        return !stored.empty();
    }
    const std::wstring quoted_exe = QuotePath(exe_path);
    return _wcsicmp(stored.c_str(), quoted_exe.c_str()) == 0 ||
           _wcsicmp(stored.c_str(), exe_path.c_str()) == 0;
}

bool SetAutoStartEnabled(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0,
                          KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        const std::wstring cmd = QuotePath(GetExecutablePath().wstring());
        const DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        st = RegSetValueExW(key, kRunValueName, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(cmd.c_str()), bytes);
    } else {
        st = RegDeleteValueW(key, kRunValueName);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

std::optional<std::wstring> PickFolderDialog(HWND owner, const std::wstring& initial_dir) {
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || !dlg) {
        return std::nullopt;
    }

    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    }
    dlg->SetTitle(L"Select GIF Folder for GIF in Dialog");

    if (!initial_dir.empty()) {
        IShellItem* init_item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial_dir.c_str(), nullptr,
                                                 IID_IShellItem,
                                                 reinterpret_cast<void**>(&init_item))) &&
            init_item) {
            dlg->SetFolder(init_item);
            init_item->Release();
        }
    }

    std::optional<std::wstring> result;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                result = std::wstring(psz);
                CoTaskMemFree(psz);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

void SetDebugLogPath(const std::string& utf8_path) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_debug_log_path = utf8_path;
}

void DebugLog(const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (!g_debug_log_path.empty()) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::ofstream out(std::filesystem::path(Utf8ToWide(g_debug_log_path)),
                          std::ios::app);
        if (out.is_open()) {
            char ts[32];
            wsprintfA(ts, "%02u:%02u:%02u.%03u",
                      st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            out << "[" << ts << "] " << msg << "\n";
        }
    }
}

}  // namespace win
