#pragma once

#include "core/config.h"
#include "core/dialog_classifier.h"

namespace core {

struct PlacementOptions {
    PreferredSide preferred_side = PreferredSide::Right;
    int gap_px = 10;
    int min_size_px = 48;
    int max_size_px = 128;
    bool match_dialog_height = true;
};

struct PlacementResult {
    Rect rect;
    PreferredSide chosen_side = PreferredSide::Right;
    bool fits_without_overlap = false;
};

PlacementResult ComputeOverlayPlacement(const Rect& dialog_rect,
                                        const Rect& work_area,
                                        int gif_w,
                                        int gif_h,
                                        double dpi_scale,
                                        const PlacementOptions& opt);

}  // namespace core
