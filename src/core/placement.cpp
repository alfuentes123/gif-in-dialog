#include "core/placement.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace core {

namespace {

enum class SideSlot {
    Right,
    Left,
    Above,
    Below,
};

Rect ClampInsideWorkArea(const Rect& r, const Rect& work_area) {
    const int w = r.width();
    const int h = r.height();
    int left = r.left;
    int top = r.top;

    if (work_area.width() > 0) {
        if (w >= work_area.width()) {
            left = work_area.left;
        } else {
            left = std::clamp(left, work_area.left, work_area.right - w);
        }
    }
    if (work_area.height() > 0) {
        if (h >= work_area.height()) {
            top = work_area.top;
        } else {
            top = std::clamp(top, work_area.top, work_area.bottom - h);
        }
    }
    return {left, top, left + w, top + h};
}

bool Intersects(const Rect& a, const Rect& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

bool FitsInside(const Rect& r, const Rect& work_area) {
    return r.left >= work_area.left && r.right <= work_area.right &&
           r.top >= work_area.top && r.bottom <= work_area.bottom;
}

Rect CandidateForSlot(SideSlot slot,
                      const Rect& dialog,
                      const Rect& work_area,
                      int w,
                      int h,
                      int gap) {
    const int dlg_cx = (dialog.left + dialog.right) / 2;
    const int dlg_cy = (dialog.top + dialog.bottom) / 2;

    int x = dialog.right + gap;
    int y = dlg_cy - h / 2;

    switch (slot) {
        case SideSlot::Right:
            x = dialog.right + gap;
            y = dlg_cy - h / 2;
            break;
        case SideSlot::Left:
            x = dialog.left - gap - w;
            y = dlg_cy - h / 2;
            break;
        case SideSlot::Above:
            x = dlg_cx - w / 2;
            y = dialog.top - gap - h;
            break;
        case SideSlot::Below:
            x = dlg_cx - w / 2;
            y = dialog.bottom + gap;
            break;
    }

    // Clamp along the perpendicular axis first so vertical/horizontal centering
    // doesn't push the overlay past the taskbar or monitor top/sides.
    if (slot == SideSlot::Right || slot == SideSlot::Left) {
        if (work_area.height() > h) {
            y = std::clamp(y, work_area.top, work_area.bottom - h);
        } else if (work_area.height() > 0) {
            y = work_area.top;
        }
    } else {
        if (work_area.width() > w) {
            x = std::clamp(x, work_area.left, work_area.right - w);
        } else if (work_area.width() > 0) {
            x = work_area.left;
        }
    }

    return {x, y, x + w, y + h};
}

PreferredSide ToPreferredSide(SideSlot slot) {
    switch (slot) {
        case SideSlot::Right:
            return PreferredSide::Right;
        case SideSlot::Left:
            return PreferredSide::Left;
        case SideSlot::Above:
        case SideSlot::Below:
            return PreferredSide::Auto;
    }
    return PreferredSide::Right;
}

}  // namespace

PlacementResult ComputeOverlayPlacement(const Rect& dialog_rect,
                                        const Rect& work_area,
                                        int gif_w,
                                        int gif_h,
                                        double dpi_scale,
                                        const PlacementOptions& opt) {
    if (gif_w <= 0 || gif_h <= 0) {
        gif_w = 64;
        gif_h = 64;
    }
    const double scale = std::max(0.5, dpi_scale);
    const int gap = std::max(0, static_cast<int>(std::lround(opt.gap_px * scale)));
    const int min_sz = std::max(16, static_cast<int>(std::lround(opt.min_size_px * scale)));
    const int max_sz = std::max(min_sz, static_cast<int>(std::lround(opt.max_size_px * scale)));

    int cap = max_sz;
    if (opt.match_dialog_height && dialog_rect.height() > 0) {
        cap = std::clamp(dialog_rect.height(), min_sz, max_sz);
    }

    const int nat_w = std::max(1, static_cast<int>(std::lround(gif_w * scale)));
    const int nat_h = std::max(1, static_cast<int>(std::lround(gif_h * scale)));
    const int nat_max = std::max(nat_w, nat_h);

    int target_max = nat_max;
    if (nat_max > cap) {
        target_max = cap;
    } else if (nat_max < min_sz) {
        target_max = std::min(cap, min_sz);
    }

    const double ratio = static_cast<double>(target_max) / static_cast<double>(std::max(1, nat_max));
    int w = std::max(16, static_cast<int>(std::lround(nat_w * ratio)));
    int h = std::max(16, static_cast<int>(std::lround(nat_h * ratio)));

    // Ensure strict work-area fit on very tiny screens
    if (work_area.width() > 32 && w > work_area.width() / 2) {
        const double shrink = static_cast<double>(work_area.width() / 2) / w;
        w = std::max(16, static_cast<int>(std::lround(w * shrink)));
        h = std::max(16, static_cast<int>(std::lround(h * shrink)));
    }
    if (work_area.height() > 32 && h > work_area.height() / 2) {
        const double shrink = static_cast<double>(work_area.height() / 2) / h;
        w = std::max(16, static_cast<int>(std::lround(w * shrink)));
        h = std::max(16, static_cast<int>(std::lround(h * shrink)));
    }

    std::array<SideSlot, 4> order{SideSlot::Right, SideSlot::Left, SideSlot::Above, SideSlot::Below};
    if (opt.preferred_side == PreferredSide::Left) {
        order = {SideSlot::Left, SideSlot::Right, SideSlot::Above, SideSlot::Below};
    } else if (opt.preferred_side == PreferredSide::Auto) {
        const int right_margin = work_area.right - dialog_rect.right;
        const int left_margin = dialog_rect.left - work_area.left;
        if (left_margin > right_margin) {
            order = {SideSlot::Left, SideSlot::Right, SideSlot::Above, SideSlot::Below};
        }
    }

    for (SideSlot slot : order) {
        Rect cand = CandidateForSlot(slot, dialog_rect, work_area, w, h, gap);
        if (FitsInside(cand, work_area) && !Intersects(cand, dialog_rect)) {
            return {cand, ToPreferredSide(slot), true};
        }
    }

    // Fallback: pick preferred side clamped cleanly inside work area
    Rect fallback = ClampInsideWorkArea(
        CandidateForSlot(order[0], dialog_rect, work_area, w, h, gap), work_area);
    return {fallback, ToPreferredSide(order[0]), !Intersects(fallback, dialog_rect)};
}

}  // namespace core
