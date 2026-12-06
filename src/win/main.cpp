#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "core/config.h"
#include "win/tray_app.h"
#include "win/win_utils.h"

namespace {

std::vector<std::string> ParseCommandLineUtf8() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    if (argv) {
        args.reserve(static_cast<size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            args.push_back(win::WideToUtf8(argv[i]));
        }
        LocalFree(argv);
    }
    return args;
}

void ShowHelpMessageBox() {
    MessageBoxW(
        nullptr,
        L"GIF in Dialog \u2014 Shows a small random GIF beside confirmation & alert dialogs.\n\n"
        L"Usage: gif-in-dialog.exe [options]\n"
        L"  --gifs <folder>     Folder containing .gif files\n"
        L"  --config <path>     Path to config.ini\n"
        L"  --mode <mode>       all_alerts | confirmations_only\n"
        L"  --side <side>       right | left | auto\n"
        L"  --max-size <px>     Max GIF size in logical pixels (default: 128)\n"
        L"  --no-tray           Run without a system tray icon\n"
        L"  --debug-log <path>  Write detection diagnostics to a log file\n",
        L"GIF in Dialog Help",
        MB_OK | MB_ICONINFORMATION);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    win::EnablePerMonitorDpiAwareness();

    const std::vector<std::string> args = ParseCommandLineUtf8();
    const core::CliOptions cli = core::ParseCliArgs(args);
    if (cli.show_help) {
        ShowHelpMessageBox();
        return 0;
    }

    HANDLE single_instance_mutex = CreateMutexW(nullptr, FALSE, L"Local\\GifInDialog_SingleInstance_Mutex");
    if (single_instance_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(single_instance_mutex);
        return 0;
    }

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int exit_code = 0;

    {
        win::TrayApp app(hInstance, cli);
        if (app.Initialize()) {
            exit_code = app.RunMessageLoop();
        } else {
            exit_code = 1;
        }
    }

    if (SUCCEEDED(com_hr)) {
        CoUninitialize();
    }
    if (single_instance_mutex) {
        CloseHandle(single_instance_mutex);
    }
    return exit_code;
}
