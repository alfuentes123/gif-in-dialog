#include "core/placement.h"
#include "test_runner.h"

TEST_CASE(placement_default_small_and_right_of_dialog) {
    core::PlacementOptions opt;  // PreferredSide::Right, gap=10, min=48, max=128
    const core::Rect work{0, 0, 1920, 1040};
    const core::Rect dialog{500, 400, 880, 560};  // 380x160

    // Large 480x480 GIF should scale down to <= 128px and appear on the RIGHT
    const auto res = core::ComputeOverlayPlacement(dialog, work, 480, 480, 1.0, opt);
    EXPECT_TRUE(res.fits_without_overlap);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Right);
    EXPECT_EQ(res.rect.left, dialog.right + 10);
    EXPECT_EQ(res.rect.width(), 128);
    EXPECT_EQ(res.rect.height(), 128);
    // Vertically centered around dialog midpoint y=480 -> top=480-64=416
    EXPECT_EQ(res.rect.top, 416);
}

TEST_CASE(placement_matches_short_dialog_height_and_preserves_aspect) {
    core::PlacementOptions opt;
    const core::Rect work{0, 0, 1920, 1040};
    const core::Rect dialog{500, 400, 860, 500};  // 360x100

    // Landscape 400x200 GIF beside 100px-tall dialog -> capped to 100x50
    const auto res = core::ComputeOverlayPlacement(dialog, work, 400, 200, 1.0, opt);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Right);
    EXPECT_EQ(res.rect.width(), 100);
    EXPECT_EQ(res.rect.height(), 50);

    // Small native 64x64 GIF stays small (64x64)
    const auto small_res = core::ComputeOverlayPlacement(dialog, work, 64, 64, 1.0, opt);
    EXPECT_EQ(small_res.rect.width(), 64);
    EXPECT_EQ(small_res.rect.height(), 64);

    // Tiny 20x20 GIF scales up to min_size_px (48x48)
    const auto tiny_res = core::ComputeOverlayPlacement(dialog, work, 20, 20, 1.0, opt);
    EXPECT_EQ(tiny_res.rect.width(), 48);
    EXPECT_EQ(tiny_res.rect.height(), 48);
}

TEST_CASE(placement_flips_left_near_right_edge) {
    core::PlacementOptions opt;
    const core::Rect work{0, 0, 1920, 1040};
    const core::Rect dialog{1560, 400, 1890, 560};  // Only 30px to right edge!

    const auto res = core::ComputeOverlayPlacement(dialog, work, 200, 200, 1.0, opt);
    EXPECT_TRUE(res.fits_without_overlap);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Left);
    EXPECT_EQ(res.rect.right, dialog.left - 10);
    EXPECT_EQ(res.rect.width(), 128);
}

TEST_CASE(placement_flips_above_or_below_when_neither_side_fits) {
    core::PlacementOptions opt;
    const core::Rect work{0, 0, 500, 900};
    const core::Rect dialog{40, 350, 460, 520};  // Only 40px left & right margins

    const auto res = core::ComputeOverlayPlacement(dialog, work, 200, 200, 1.0, opt);
    EXPECT_TRUE(res.fits_without_overlap);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Auto);
    // Above fits first: bottom == dialog.top - 10
    EXPECT_EQ(res.rect.bottom, dialog.top - 10);
}

TEST_CASE(placement_clamps_to_work_area_and_negative_monitor) {
    core::PlacementOptions opt;
    const core::Rect left_monitor{-1920, 0, 0, 1040};
    // Dialog near bottom-left monitor edge & taskbar
    const core::Rect dialog{-1400, 930, -1000, 1030};

    const auto res = core::ComputeOverlayPlacement(dialog, left_monitor, 200, 200, 1.0, opt);
    EXPECT_TRUE(res.fits_without_overlap);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Right);
    EXPECT_GE(res.rect.left, left_monitor.left);
    EXPECT_LE(res.rect.right, left_monitor.right);
    EXPECT_GE(res.rect.top, left_monitor.top);
    EXPECT_LE(res.rect.bottom, left_monitor.bottom);
}

TEST_CASE(placement_scales_with_high_dpi) {
    core::PlacementOptions opt;
    const core::Rect work{0, 0, 3840, 2080};
    const core::Rect dialog{1000, 800, 1760, 1120};  // 320px tall physical at 2.0x DPI

    const auto res = core::ComputeOverlayPlacement(dialog, work, 400, 400, 2.0, opt);
    EXPECT_TRUE(res.chosen_side == core::PreferredSide::Right);
    // At 2.0x DPI: gap=20, max_size=256
    EXPECT_EQ(res.rect.left, dialog.right + 20);
    EXPECT_EQ(res.rect.width(), 256);
    EXPECT_EQ(res.rect.height(), 256);
}
