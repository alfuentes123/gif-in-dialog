#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace core {

enum class GifDisposal : uint8_t {
    Unspecified = 0,
    DoNotDispose = 1,
    RestoreBackground = 2,
    RestorePrevious = 3,
};

struct RawGifFrame {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    int delay_ms = 100;
    GifDisposal disposal = GifDisposal::Unspecified;
    std::vector<uint8_t> bgra;  // Straight 32bpp BGRA (width * height * 4)
};

struct ComposedFrame {
    int width = 0;
    int height = 0;
    int delay_ms = 100;
    std::vector<uint8_t> pbgra;  // Premultiplied 32bpp BGRA for Win32 UpdateLayeredWindow
};

struct AnimatedGif {
    int logical_width = 0;
    int logical_height = 0;
    int target_width = 0;
    int target_height = 0;
    std::vector<ComposedFrame> frames;
};

int NormalizeGifDelayMs(int raw_delay_ms);

// Converts straight BGRA to premultiplied BGRA and resizes to (dst_w, dst_h).
std::vector<uint8_t> ResizeAndPremultiplyBgra(const uint8_t* src_bgra,
                                              int src_w,
                                              int src_h,
                                              int dst_w,
                                              int dst_h);

// Streaming compositor that composites one raw GIF frame at a time without buffering
// all unscaled frames in memory simultaneously.
class GifStreamCompositor {
public:
    GifStreamCompositor(int logical_w,
                        int logical_h,
                        size_t total_frame_count,
                        int target_w,
                        int target_h,
                        size_t max_memory_bytes = 16 * 1024 * 1024);

    bool IsValid() const { return valid_; }
    void PushFrame(const RawGifFrame& rf);
    AnimatedGif Finish();

private:
    static constexpr int kMaxCanvasDim = 8192;

    bool valid_ = false;
    int logical_w_ = 0;
    int logical_h_ = 0;
    int target_w_ = 0;
    int target_h_ = 0;
    size_t stride_ = 1;
    size_t frame_index_ = 0;

    std::vector<uint8_t> canvas_;
    std::vector<uint8_t> prev_canvas_;
    AnimatedGif result_;
};

// Composites raw GIF frames honoring disposal modes and outputs scaled premultiplied BGRA frames.
AnimatedGif ComposeGifFrames(int logical_w,
                             int logical_h,
                             const std::vector<RawGifFrame>& raw_frames,
                             int target_w,
                             int target_h,
                             size_t max_memory_bytes = 16 * 1024 * 1024);

}  // namespace core
