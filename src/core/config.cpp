#include "core/config.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace core {

namespace {

std::string Trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string Unquote(const std::string& s) {
    if (s.size() >= 2) {
        if ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'')) {
            return s.substr(1, s.size() - 2);
        }
    }
    return s;
}

bool ParseBool(const std::string& val, bool& out) {
    const std::string low = ToLowerAscii(Trim(val));
    if (low == "true" || low == "1" || low == "yes" || low == "on") {
        out = true;
        return true;
    }
    if (low == "false" || low == "0" || low == "no" || low == "off") {
        out = false;
        return true;
    }
    return false;
}

bool ParseInt(const std::string& val, int& out, int min_v, int max_v) {
    const std::string t = Trim(val);
    if (t.empty()) return false;
    try {
        size_t idx = 0;
        int parsed = std::stoi(t, &idx, 10);
        if (idx != t.size()) return false;
        out = std::clamp(parsed, min_v, max_v);
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<std::string> ParseCsvLower(const std::string& val) {
    std::vector<std::string> result;
    std::string current;
    bool in_double = false;
    bool in_single = false;

    auto flush_item = [&]() {
        std::string cleaned = ToLowerAscii(Unquote(Trim(current)));
        current.clear();
        if (!cleaned.empty()) {
            result.push_back(std::move(cleaned));
        }
    };

    for (char ch : val) {
        if (ch == '"' && !in_single) {
            in_double = !in_double;
            current.push_back(ch);
        } else if (ch == '\'' && !in_double) {
            in_single = !in_single;
            current.push_back(ch);
        } else if (ch == ',' && !in_double && !in_single) {
            flush_item();
        } else {
            current.push_back(ch);
        }
    }
    flush_item();
    return result;
}

bool NeedsIniQuoting(const std::string& s, bool is_csv_item) {
    if (s.empty()) return false;
    if (std::isspace(static_cast<unsigned char>(s.front())) ||
        std::isspace(static_cast<unsigned char>(s.back()))) {
        return true;
    }
    for (char ch : s) {
        if (ch == '#' || ch == ';' || ch == '\'' || (is_csv_item && ch == ',')) {
            return true;
        }
    }
    return false;
}

std::string FormatIniValue(const std::string& s, bool is_csv_item = false) {
    if (!NeedsIniQuoting(s, is_csv_item)) {
        return s;
    }
    if (s.find('"') == std::string::npos) {
        return "\"" + s + "\"";
    }
    return "'" + s + "'";
}

std::string JoinCsv(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ",";
        out += FormatIniValue(items[i], true);
    }
    return out;
}

std::string StripInlineComment(const std::string& raw) {
    bool in_double = false;
    bool in_single = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (ch == '"' && !in_single) {
            in_double = !in_double;
        } else if (ch == '\'' && !in_double) {
            in_single = !in_single;
        } else if (!in_double && !in_single && (ch == '#' || ch == ';')) {
            if (i == 0 || std::isspace(static_cast<unsigned char>(raw[i - 1]))) {
                return raw.substr(0, i);
            }
        }
    }
    return raw;
}

}  // namespace

std::string DetectionModeToString(DetectionMode mode) {
    switch (mode) {
        case DetectionMode::AllAlerts:
            return "all_alerts";
        case DetectionMode::ConfirmationsOnly:
            return "confirmations_only";
    }
    return "all_alerts";
}

bool ParseDetectionMode(const std::string& text, DetectionMode& out) {
    const std::string low = ToLowerAscii(Trim(text));
    if (low == "all_alerts" || low == "all" || low == "alerts") {
        out = DetectionMode::AllAlerts;
        return true;
    }
    if (low == "confirmations_only" || low == "confirmations" || low == "confirm") {
        out = DetectionMode::ConfirmationsOnly;
        return true;
    }
    return false;
}

std::string PreferredSideToString(PreferredSide side) {
    switch (side) {
        case PreferredSide::Right:
            return "right";
        case PreferredSide::Left:
            return "left";
        case PreferredSide::Auto:
            return "auto";
    }
    return "right";
}

bool ParsePreferredSide(const std::string& text, PreferredSide& out) {
    const std::string low = ToLowerAscii(Trim(text));
    if (low == "right") {
        out = PreferredSide::Right;
        return true;
    }
    if (low == "left") {
        out = PreferredSide::Left;
        return true;
    }
    if (low == "auto") {
        out = PreferredSide::Auto;
        return true;
    }
    return false;
}

bool ParseConfigIni(const std::string& content, AppConfig& cfg) {
    std::istringstream stream(content);
    std::string line;
    std::string current_section;

    // Strip UTF-8 BOM if present
    bool first_line = true;
    bool has_content = false;
    while (std::getline(stream, line)) {
        if (first_line) {
            first_line = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!Trim(line).empty()) {
            has_content = true;
        }
        std::string trimmed = Trim(StripInlineComment(line));
        if (trimmed.empty()) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current_section = ToLowerAscii(Trim(trimmed.substr(1, trimmed.size() - 2)));
            continue;
        }
        const size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = ToLowerAscii(Trim(trimmed.substr(0, eq)));
        const std::string val = Unquote(Trim(trimmed.substr(eq + 1)));

        if (current_section.empty() || current_section == "general") {
            if (key == "gif_folder") {
                if (!val.empty()) cfg.gif_folder = val;
            } else if (key == "detection_mode") {
                DetectionMode m;
                if (ParseDetectionMode(val, m)) cfg.detection_mode = m;
            } else if (key == "enabled") {
                ParseBool(val, cfg.enabled);
            }
        }
        if (current_section.empty() || current_section == "display") {
            if (key == "preferred_side") {
                PreferredSide s;
                if (ParsePreferredSide(val, s)) cfg.preferred_side = s;
            } else if (key == "gap_px") {
                ParseInt(val, cfg.gap_px, 0, 128);
            } else if (key == "min_gif_size_px") {
                ParseInt(val, cfg.min_gif_size_px, 16, 512);
            } else if (key == "max_gif_size_px") {
                ParseInt(val, cfg.max_gif_size_px, 24, 512);
            } else if (key == "match_dialog_height") {
                ParseBool(val, cfg.match_dialog_height);
            }
        }
        if (current_section.empty() || current_section == "detection") {
            if (key == "min_dialog_width_px") {
                ParseInt(val, cfg.min_dialog_width_px, 40, 2000);
            } else if (key == "min_dialog_height_px") {
                ParseInt(val, cfg.min_dialog_height_px, 30, 2000);
            } else if (key == "max_dialog_width_px") {
                ParseInt(val, cfg.max_dialog_width_px, 100, 4000);
            } else if (key == "max_dialog_height_px") {
                ParseInt(val, cfg.max_dialog_height_px, 80, 4000);
            } else if (key == "exclude_processes") {
                cfg.exclude_processes = ParseCsvLower(val);
            } else if (key == "exclude_titles") {
                cfg.exclude_titles = ParseCsvLower(val);
            }
        }
    }

    if (cfg.min_gif_size_px > cfg.max_gif_size_px) {
        cfg.min_gif_size_px = cfg.max_gif_size_px;
    }
    if (cfg.min_dialog_width_px > cfg.max_dialog_width_px) {
        cfg.min_dialog_width_px = cfg.max_dialog_width_px;
    }
    if (cfg.min_dialog_height_px > cfg.max_dialog_height_px) {
        cfg.min_dialog_height_px = cfg.max_dialog_height_px;
    }
    return has_content;
}

std::string SerializeConfigIni(const AppConfig& cfg) {
    std::ostringstream out;
    out << "# GIF in Dialog Configuration\n";
    out << "# Edit and save, then choose 'Reload Config & GIFs' from the tray menu.\n\n";
    out << "[general]\n";
    out << "# Folder containing .gif files (relative to gif-in-dialog.exe or an absolute path)\n";
    out << "gif_folder = " << FormatIniValue(cfg.gif_folder) << "\n";
    out << "# all_alerts = small modal/alert & confirmation dialogs; confirmations_only = 2+ button confirm dialogs\n";
    out << "detection_mode = " << DetectionModeToString(cfg.detection_mode) << "\n";
    out << "enabled = " << (cfg.enabled ? "true" : "false") << "\n\n";

    out << "[display]\n";
    out << "# Where to show the GIF relative to dialogs: right, left, or auto\n";
    out << "preferred_side = " << PreferredSideToString(cfg.preferred_side) << "\n";
    out << "gap_px = " << cfg.gap_px << "\n";
    out << "min_gif_size_px = " << cfg.min_gif_size_px << "\n";
    out << "max_gif_size_px = " << cfg.max_gif_size_px << "\n";
    out << "match_dialog_height = " << (cfg.match_dialog_height ? "true" : "false") << "\n\n";

    out << "[detection]\n";
    out << "min_dialog_width_px = " << cfg.min_dialog_width_px << "\n";
    out << "min_dialog_height_px = " << cfg.min_dialog_height_px << "\n";
    out << "max_dialog_width_px = " << cfg.max_dialog_width_px << "\n";
    out << "max_dialog_height_px = " << cfg.max_dialog_height_px << "\n";
    out << "exclude_processes = " << JoinCsv(cfg.exclude_processes) << "\n";
    out << "exclude_titles = " << JoinCsv(cfg.exclude_titles) << "\n";
    return out.str();
}

bool LoadConfigFile(const std::filesystem::path& path, AppConfig& cfg) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        return false;
    }
    return ParseConfigIni(ss.str(), cfg);
}

bool SaveConfigFile(const std::filesystem::path& path, const AppConfig& cfg) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    const std::string serialized = SerializeConfigIni(cfg);
    out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    return out.good();
}

CliOptions ParseCliArgs(const std::vector<std::string>& args) {
    CliOptions cli;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next_val = [&](std::string& out) -> bool {
            if (i + 1 < args.size()) {
                out = args[++i];
                return true;
            }
            return false;
        };

        if (a == "-h" || a == "--help" || a == "/?") {
            cli.show_help = true;
        } else if (a == "--no-tray") {
            cli.no_tray = true;
        } else if (a == "--config") {
            next_val(cli.config_path);
        } else if (a == "--gifs") {
            std::string val;
            if (next_val(val)) {
                cli.has_gif_folder = true;
                cli.gif_folder = val;
            }
        } else if (a == "--mode") {
            std::string val;
            if (next_val(val)) {
                DetectionMode m;
                if (ParseDetectionMode(val, m)) {
                    cli.has_mode = true;
                    cli.mode = m;
                }
            }
        } else if (a == "--side") {
            std::string val;
            if (next_val(val)) {
                PreferredSide s;
                if (ParsePreferredSide(val, s)) {
                    cli.has_side = true;
                    cli.side = s;
                }
            }
        } else if (a == "--max-size") {
            std::string val;
            int sz = 128;
            if (next_val(val) && ParseInt(val, sz, 24, 512)) {
                cli.has_max_size = true;
                cli.max_size = sz;
            }
        } else if (a == "--debug-log") {
            next_val(cli.debug_log);
        }
    }
    return cli;
}

void ApplyCliOverrides(AppConfig& cfg, const CliOptions& cli) {
    if (cli.has_gif_folder && !cli.gif_folder.empty()) {
        cfg.gif_folder = cli.gif_folder;
    }
    if (cli.has_mode) {
        cfg.detection_mode = cli.mode;
    }
    if (cli.has_side) {
        cfg.preferred_side = cli.side;
    }
    if (cli.has_max_size) {
        cfg.max_gif_size_px = cli.max_size;
        if (cfg.min_gif_size_px > cfg.max_gif_size_px) {
            cfg.min_gif_size_px = cfg.max_gif_size_px;
        }
    }
    if (cli.no_tray) {
        cfg.no_tray = true;
    }
    if (!cli.debug_log.empty()) {
        cfg.debug_log_path = cli.debug_log;
    }
}

}  // namespace core
