#pragma once

#include "core/config.h"

#include <string>
#include <vector>

namespace core {

struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool empty() const { return width() <= 0 || height() <= 0; }
};

struct DialogCandidate {
    std::string class_name;
    std::string title;
    std::string process_name;
    std::string body_text;
    std::vector<std::string> button_labels;

    Rect rect;
    double dpi_scale = 1.0;

    bool is_win32_dialog = false;
    bool is_uia_dialog = false;
    bool is_modal = false;
    bool has_owner = false;

    bool is_tool_window = false;
    bool is_topmost = false;
    bool is_cloaked = false;
    bool is_minimized_or_maximized = false;

    bool has_file_picker_child = false;
    bool has_tab_control = false;
    bool has_multiline_or_many_inputs = false;

    int button_count = 0;
};

struct ClassificationResult {
    bool should_show = false;
    std::string reason;
};

std::string NormalizeButtonLabel(const std::string& raw);
ClassificationResult ClassifyDialog(const DialogCandidate& candidate, const AppConfig& cfg);

}  // namespace core
