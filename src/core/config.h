#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace core {

enum class DetectionMode {
    AllAlerts,
    ConfirmationsOnly,
};

enum class PreferredSide {
    Right,
    Left,
    Auto,
};

struct AppConfig {
    // [general]
    std::string gif_folder = "gifs";
    DetectionMode detection_mode = DetectionMode::AllAlerts;
    bool enabled = true;

    // [display]
    PreferredSide preferred_side = PreferredSide::Right;
    int gap_px = 10;
    int min_gif_size_px = 48;
    int max_gif_size_px = 128;
    bool match_dialog_height = true;

    // [detection]
    int min_dialog_width_px = 140;
    int min_dialog_height_px = 70;
    int max_dialog_width_px = 820;
    int max_dialog_height_px = 620;
    std::vector<std::string> exclude_processes = {
        "searchhost.exe",
        "startmenuexperiencehost.exe",
        "shellexperiencehost.exe",
        "textinputhost.exe",
        "lockapp.exe",
        "snippingtool.exe",
        "screenclippinghost.exe",
        "taskmgr.exe",
    };
    std::vector<std::string> exclude_titles = {
        "open",
        "save as",
        "browse",
        "select folder",
        "choose file",
        "print",
        "page setup",
        "find",
        "replace",
        "find and replace",
        "font",
        "color",
        "run",
        "settings",
        "preferences",
        "options",
        "about",
    };

    // Runtime / CLI flags (not necessarily persisted)
    bool no_tray = false;
    std::string debug_log_path;
};

struct CliOptions {
    std::string config_path;
    bool has_gif_folder = false;
    std::string gif_folder;
    bool has_mode = false;
    DetectionMode mode = DetectionMode::AllAlerts;
    bool has_side = false;
    PreferredSide side = PreferredSide::Right;
    bool has_max_size = false;
    int max_size = 128;
    bool no_tray = false;
    std::string debug_log;
    bool show_help = false;
};

std::string DetectionModeToString(DetectionMode mode);
bool ParseDetectionMode(const std::string& text, DetectionMode& out);

std::string PreferredSideToString(PreferredSide side);
bool ParsePreferredSide(const std::string& text, PreferredSide& out);

bool ParseConfigIni(const std::string& content, AppConfig& cfg);
std::string SerializeConfigIni(const AppConfig& cfg);

bool LoadConfigFile(const std::filesystem::path& path, AppConfig& cfg);
bool SaveConfigFile(const std::filesystem::path& path, const AppConfig& cfg);

CliOptions ParseCliArgs(const std::vector<std::string>& args);
void ApplyCliOverrides(AppConfig& cfg, const CliOptions& cli);

}  // namespace core
