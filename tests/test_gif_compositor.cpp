#include "core/gif_compositor.h"
#include "test_runner.h"

#include <vector>

namespace {

core::RawGifFrame MakeSolidFrame(int left,
                                 int top,
                                 int w,
                                 int h,
                                 uint8_t b,
                                 uint8_t g,
                                 uint8_t r,
                                 uint8_t a,
                                 int delay_ms,
                                 core::GifDisposal disposal) {
    core::RawGifFrame f;
    f.left = left;
    f.top = top;
    f.width = w;
    f.height = h;
    f.delay_ms = delay_ms;
    f.disposal = disposal;
    f.bgra.resize(static_cast<size_t>(w) * h * 4);
    for (int i = 0; i < w * h; ++i) {
        f.bgra[i * 4 + 0] = b;
        f.bgra[i * 4 + 1] = g;
        f.bgra[i * 4 + 2] = r;
        f.bgra[i * 4 + 3] = a;
    }
    return f;
}

}  // namespace

TEST_CASE(gif_compositor_delay_normalization) {
    EXPECT_EQ(core::NormalizeGifDelayMs(0), 100);
    EXPECT_EQ(core::NormalizeGifDelayMs(10), 100);
    EXPECT_EQ(core::NormalizeGifDelayMs(20), 20);
    EXPECT_EQ(core::NormalizeGifDelayMs(80), 80);
    EXPECT_EQ(core::NormalizeGifDelayMs(50000), 10000);
}

TEST_CASE(gif_compositor_premultiplication_and_resize) {
    // Straight BGRA: (200, 100, 50, alpha=128) -> premul ~ (100, 50, 25, 128)
    const std::vector<uint8_t> src = {200, 100, 50, 128};
    const auto p = core::ResizeAndPremultiplyBgra(src.data(), 1, 1, 1, 1);
    EXPECT_EQ(p.size(), static_cast<size_t>(4));
    EXPECT_EQ(p[3], static_cast<uint8_t>(128));
    EXPECT_LE(p[0], p[3]);
    EXPECT_LE(p[1], p[3]);
    EXPECT_LE(p[2], p[3]);
    EXPECT_EQ(p[0], static_cast<uint8_t>(100));
    EXPECT_EQ(p[1], static_cast<uint8_t>(50));
    EXPECT_EQ(p[2], static_cast<uint8_t>(25));

    // Downscale 4x4 opaque red -> 2x2 opaque red
    std::vector<uint8_t> big(4 * 4 * 4);
    for (int i = 0; i < 16; ++i) {
        big[i * 4 + 0] = 10;
        big[i * 4 + 1] = 20;
        big[i * 4 + 2] = 240;
        big[i * 4 + 3] = 255;
    }
    const auto small = core::ResizeAndPremultiplyBgra(big.data(), 4, 4, 2, 2);
    EXPECT_EQ(small.size(), static_cast<size_t>(2 * 2 * 4));
    EXPECT_EQ(small[2], static_cast<uint8_t>(240));
    EXPECT_EQ(small[3], static_cast<uint8_t>(255));
}

TEST_CASE(gif_compositor_all_disposal_modes) {
    // 2x2 canvas testing DoNotDispose, RestoreBackground, RestorePrevious
    // Frame 0: full 2x2 blue, DoNotDispose
    auto f0 = MakeSolidFrame(0, 0, 2, 2, 255, 0, 0, 255, 50, core::GifDisposal::DoNotDispose);
    // Frame 1: 1x1 green at (0,0), RestorePrevious
    auto f1 = MakeSolidFrame(0, 0, 1, 1, 0, 255, 0, 255, 60, core::GifDisposal::RestorePrevious);
    // Frame 2: 1x1 red at (1,0), RestoreBackground
    auto f2 = MakeSolidFrame(1, 0, 1, 1, 0, 0, 255, 255, 70, core::GifDisposal::RestoreBackground);
    // Frame 3: transparent at (1,0) — checks that (0,0) reverted to blue and (1,0) was cleared!
    auto f3 = MakeSolidFrame(0, 0, 1, 1, 0, 0, 0, 0, 80, core::GifDisposal::Unspecified);

    const auto anim = core::ComposeGifFrames(2, 2, {f0, f1, f2, f3}, 2, 2);
    EXPECT_EQ(anim.frames.size(), static_cast<size_t>(4));

    // Frame 1 pixel (0,0) should be green
    EXPECT_EQ(anim.frames[1].pbgra[1], static_cast<uint8_t>(255));
    // Frame 2 pixel (0,0) reverted to blue from RestorePrevious; pixel (1,0) is red
    EXPECT_EQ(anim.frames[2].pbgra[0], static_cast<uint8_t>(255));
    EXPECT_EQ(anim.frames[2].pbgra[1 * 4 + 2], static_cast<uint8_t>(255));
    // Frame 3 pixel (1,0) was cleared to transparent by RestoreBackground
    EXPECT_EQ(anim.frames[3].pbgra[1 * 4 + 3], static_cast<uint8_t>(0));
}

TEST_CASE(gif_compositor_memory_budget_subsamples_and_preserves_duration) {
    std::vector<core::RawGifFrame> many;
    for (int i = 0; i < 20; ++i) {
        many.push_back(MakeSolidFrame(0, 0, 10, 10, 0, 128, 255, 255, 50, core::GifDisposal::DoNotDispose));
    }
    // Each 10x10 frame = 400 bytes; 2000 byte budget -> max 5 frames (stride = 4)
    const auto anim = core::ComposeGifFrames(10, 10, many, 10, 10, 2000);
    EXPECT_EQ(anim.frames.size(), static_cast<size_t>(5));
    int total_ms = 0;
    for (const auto& f : anim.frames) {
        EXPECT_EQ(f.delay_ms, 200);
        total_ms += f.delay_ms;
    }
    EXPECT_EQ(total_ms, 20 * 50);

    // Oversized canvas dimensions are safely rejected
    core::GifStreamCompositor invalid_comp(20000, 20000, 1, 128, 128);
    EXPECT_FALSE(invalid_comp.IsValid());
}
