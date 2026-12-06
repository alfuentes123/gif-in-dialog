#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>

#include "core/dialog_classifier.h"

namespace win {

std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);

void EnablePerMonitorDpiAwareness();
double GetWindowDpiScale(HWND hwnd);

core::Rect GetVisibleWindowRect(HWND hwnd);
bool IsWindowCloaked(HWND hwnd);
core::Rect GetMonitorWorkAreaForRect(const core::Rect& rect);

std::filesystem::path GetExecutablePath();
std::filesystem::path GetExecutableDir();

std::string GetWindowClassUtf8(HWND hwnd);
std::string GetWindowTitleUtf8(HWND hwnd);
std::string GetProcessBasename(DWORD pid);

bool IsDirectoryWritable(const std::filesystem::path& dir);

bool IsAutoStartEnabled();
bool SetAutoStartEnabled(bool enable);

std::optional<std::wstring> PickFolderDialog(HWND owner, const std::wstring& initial_dir);

void SetDebugLogPath(const std::string& utf8_path);
void DebugLog(const std::string& msg);

}  // namespace win
