#include "core/dialog_classifier.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace core {

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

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

bool EndsWith(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
    if (s.size() < prefix.size()) return false;
    return s.compare(0, prefix.size(), prefix) == 0;
}

bool IsIgnoredSystemClass(const std::string& class_name) {
    static const std::array<const char*, 9> kIgnored = {
        "GifInDialogOverlayClass",
        "GifInDialogTrayClass",
        "Shell_TrayWnd",
        "Shell_SecondaryTrayWnd",
        "NotifyIconOverflowWindow",
        "CabinetWClass",
        "ExploreWClass",
        "Progman",
        "WorkerW",
    };
    for (const char* cls : kIgnored) {
        if (class_name == cls) {
            return true;
        }
    }
    return false;
}

bool IsTitleExcluded(const std::string& raw_title, const std::vector<std::string>& exclude_titles) {
    const std::string title = ToLowerAscii(Trim(raw_title));
    if (title.empty()) {
        return false;
    }
    // Never exclude explicit confirmations or question prompts
    if (title.find("confirm") != std::string::npos || title.back() == '?') {
        return false;
    }
    if (EndsWith(title, " properties") || title == "properties") {
        return true;
    }

    static const std::array<const char*, 11> kSafePrefixes = {
        "about",
        "settings",
        "preferences",
        "options",
        "select folder",
        "choose file",
        "browse for",
        "find and replace",
        "find & replace",
        "page setup",
        "print setup",
    };

    for (const char* pfx : kSafePrefixes) {
        if (title == pfx) {
            return true;
        }
        if (StartsWith(title, pfx)) {
            const char next = title[std::char_traits<char>::length(pfx)];
            if (next == ' ' || next == '.' || next == ':' || next == '-' || next == '(') {
                return true;
            }
        }
    }

    for (const std::string& ex_raw : exclude_titles) {
        const std::string ex = ToLowerAscii(Trim(ex_raw));
        if (ex.empty()) continue;
        if (title == ex || title == ex + "...") {
            return true;
        }
    }
    return false;
}

bool IsConfirmationButton(const std::string& normalized) {
    if (normalized.empty()) return false;

    static const std::array<const char*, 42> kExactKeywords = {
        "yes",
        "no",
        "ok",
        "cancel",
        "save",
        "don't save",
        "dont save",
        "do not save",
        "delete",
        "remove",
        "replace",
        "overwrite",
        "discard",
        "confirm",
        "continue",
        "proceed",
        "leave",
        "stay",
        "exit",
        "quit",
        "close",
        "restart",
        "retry",
        "abort",
        "ignore",
        "apply",
        "allow",
        "deny",
        "accept",
        "decline",
        "keep",
        "skip",
        "merge",
        "reset",
        "clear",
        "erase",
        "uninstall",
        "install",
        "update",
        "yes to all",
        "no to all",
        "reload",
    };

    for (const char* kw : kExactKeywords) {
        if (normalized == kw) {
            return true;
        }
    }

    static const std::array<const char*, 12> kPrefixKeywords = {
        "yes ",
        "no ",
        "delete ",
        "save ",
        "don't save ",
        "replace ",
        "skip ",
        "discard ",
        "leave ",
        "continue ",
        "remove ",
        "overwrite ",
    };

    for (const char* pfx : kPrefixKeywords) {
        if (StartsWith(normalized, pfx)) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::string NormalizeButtonLabel(const std::string& raw) {
    std::string no_amp;
    no_amp.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        // Strip localized Win32 mnemonic suffix like "(&Y)" or "(&D)"
        if (raw[i] == '(' && i + 3 < raw.size() && raw[i + 1] == '&' &&
            std::isalnum(static_cast<unsigned char>(raw[i + 2])) && raw[i + 3] == ')') {
            i += 3;
            continue;
        }
        if (raw[i] == '&') {
            if (i + 1 < raw.size() && raw[i + 1] == '&') {
                no_amp.push_back('&');
                ++i;
            }
            continue;
        }
        no_amp.push_back(raw[i]);
    }

    std::string out = ToLowerAscii(Trim(no_amp));
    // Strip trailing ASCII or UTF-8 ellipsis (U+2026) and punctuation often placed on buttons
    for (;;) {
        out = Trim(out);
        if (!out.empty() && (out.back() == '.' || out.back() == '!' || out.back() == ':')) {
            out.pop_back();
            continue;
        }
        if (out.size() >= 3 &&
            static_cast<unsigned char>(out[out.size() - 3]) == 0xE2 &&
            static_cast<unsigned char>(out[out.size() - 2]) == 0x80 &&
            static_cast<unsigned char>(out[out.size() - 1]) == 0xA6) {
            out.erase(out.size() - 3);
            continue;
        }
        break;
    }
    return out;
}

ClassificationResult ClassifyDialog(const DialogCandidate& c, const AppConfig& cfg) {
    if (!cfg.enabled) {
        return {false, "paused"};
    }
    if (c.rect.empty()) {
        return {false, "empty_rect"};
    }
    if (c.is_cloaked) {
        return {false, "cloaked"};
    }
    if (c.is_minimized_or_maximized) {
        return {false, "minimized_or_maximized"};
    }
    if (c.is_tool_window) {
        return {false, "tool_window"};
    }
    if (IsIgnoredSystemClass(c.class_name)) {
        return {false, "ignored_system_class"};
    }

    const std::string proc_low = ToLowerAscii(Trim(c.process_name));
    if (!proc_low.empty()) {
        for (const std::string& ex_proc : cfg.exclude_processes) {
            if (proc_low == ToLowerAscii(Trim(ex_proc))) {
                return {false, "excluded_process:" + proc_low};
            }
        }
    }

    const double scale = std::max(0.5, c.dpi_scale);
    const int logical_w = static_cast<int>(std::lround(c.rect.width() / scale));
    const int logical_h = static_cast<int>(std::lround(c.rect.height() / scale));
    if (logical_w < cfg.min_dialog_width_px || logical_h < cfg.min_dialog_height_px) {
        return {false, "too_small"};
    }
    if (logical_w > cfg.max_dialog_width_px || logical_h > cfg.max_dialog_height_px) {
        return {false, "too_large"};
    }

    if (c.has_file_picker_child) {
        return {false, "file_picker"};
    }
    if (c.has_tab_control) {
        return {false, "tabbed_dialog"};
    }
    if (c.has_multiline_or_many_inputs) {
        return {false, "multi_input_form"};
    }
    if (IsTitleExcluded(c.title, cfg.exclude_titles)) {
        return {false, "excluded_title:" + c.title};
    }

    const int effective_buttons = std::max(c.button_count, static_cast<int>(c.button_labels.size()));
    if (effective_buttons < 1) {
        return {false, "no_buttons"};
    }
    if (effective_buttons > 6) {
        return {false, "too_many_buttons"};
    }

    int keyword_hits = 0;
    for (const std::string& raw_btn : c.button_labels) {
        const std::string norm = NormalizeButtonLabel(raw_btn);
        if (IsConfirmationButton(norm)) {
            ++keyword_hits;
        }
    }

    const bool has_dialog_signal =
        c.is_win32_dialog ||
        c.is_uia_dialog ||
        (c.has_owner && c.is_modal) ||
        (effective_buttons >= 2 && keyword_hits >= 1);

    if (!has_dialog_signal) {
        return {false, "missing_dialog_signal"};
    }

    if (cfg.detection_mode == DetectionMode::ConfirmationsOnly) {
        if (effective_buttons < 2) {
            return {false, "confirm_mode_needs_2_buttons"};
        }
        if (keyword_hits < 1) {
            return {false, "confirm_mode_no_keyword"};
        }
        return {true, "matched_confirmation"};
    }

    return {true, "matched_alert_or_dialog"};
}

}  // namespace core
