#include "core/gif_compositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace core {

namespace {

inline uint8_t ClampU8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

void AlphaBlendOver(uint8_t* dst_px, const uint8_t* src_px) {
    const uint8_t sa = src_px[3];
    if (sa == 0) {
        return;
    }
    if (sa == 255) {
        dst_px[0] = src_px[0];
        dst_px[1] = src_px[1];
        dst_px[2] = src_px[2];
        dst_px[3] = 255;
        return;
    }
    // Source-over in straight alpha onto straight-alpha canvas
    const int da = dst_px[3];
    const int inv_sa = 255 - sa;
    const int out_a_255 = sa * 255 + da * inv_sa;
    if (out_a_255 == 0) {
        dst_px[0] = dst_px[1] = dst_px[2] = dst_px[3] = 0;
        return;
    }
    for (int c = 0; c < 3; ++c) {
        const int num = src_px[c] * sa * 255 + dst_px[c] * da * inv_sa;
        dst_px[c] = ClampU8((num + out_a_255 / 2) / out_a_255);
    }
    dst_px[3] = ClampU8((out_a_255 + 127) / 255);
}

}  // namespace

int NormalizeGifDelayMs(int raw_delay_ms) {
    if (raw_delay_ms <= 10) {
        return 100;
    }
    return std::clamp(raw_delay_ms, 20, 10000);
}

std::vector<uint8_t> ResizeAndPremultiplyBgra(const uint8_t* src_bgra,
                                              int src_w,
                                              int src_h,
                                              int dst_w,
                                              int dst_h) {
    if (!src_bgra || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return {};
    }

    // Premultiply source pixels first so bilinear filtering never bleeds transparent RGB colors
    std::vector<uint8_t> premul(static_cast<size_t>(src_w) * src_h * 4);
    for (size_t i = 0; i < static_cast<size_t>(src_w) * src_h; ++i) {
        const uint8_t b = src_bgra[i * 4 + 0];
        const uint8_t g = src_bgra[i * 4 + 1];
        const uint8_t r = src_bgra[i * 4 + 2];
        const uint8_t a = src_bgra[i * 4 + 3];
        if (a == 255) {
            premul[i * 4 + 0] = b;
            premul[i * 4 + 1] = g;
            premul[i * 4 + 2] = r;
            premul[i * 4 + 3] = 255;
        } else if (a == 0) {
            premul[i * 4 + 0] = 0;
            premul[i * 4 + 1] = 0;
            premul[i * 4 + 2] = 0;
            premul[i * 4 + 3] = 0;
        } else {
            premul[i * 4 + 0] = static_cast<uint8_t>((b * a + 127) / 255);
            premul[i * 4 + 1] = static_cast<uint8_t>((g * a + 127) / 255);
            premul[i * 4 + 2] = static_cast<uint8_t>((r * a + 127) / 255);
            premul[i * 4 + 3] = a;
        }
    }

    if (src_w == dst_w && src_h == dst_h) {
        return premul;
    }

    std::vector<uint8_t> out(static_cast<size_t>(dst_w) * dst_h * 4, 0);
    const double scale_x = static_cast<double>(src_w) / dst_w;
    const double scale_y = static_cast<double>(src_h) / dst_h;
    const bool downscaling = (dst_w < src_w || dst_h < src_h);

    for (int dy = 0; dy < dst_h; ++dy) {
        for (int dx = 0; dx < dst_w; ++dx) {
            double c_acc[4] = {0.0, 0.0, 0.0, 0.0};
            if (downscaling && scale_x >= 1.5 && scale_y >= 1.5) {
                // Box/area sampling for clean downscaling without aliasing
                const int x0 = std::clamp(static_cast<int>(std::floor(dx * scale_x)), 0, src_w - 1);
                const int x1 = std::clamp(static_cast<int>(std::ceil((dx + 1) * scale_x)), x0 + 1, src_w);
                const int y0 = std::clamp(static_cast<int>(std::floor(dy * scale_y)), 0, src_h - 1);
                const int y1 = std::clamp(static_cast<int>(std::ceil((dy + 1) * scale_y)), y0 + 1, src_h);
                const int count = (x1 - x0) * (y1 - y0);
                for (int sy = y0; sy < y1; ++sy) {
                    for (int sx = x0; sx < x1; ++sx) {
                        const uint8_t* p = &premul[(static_cast<size_t>(sy) * src_w + sx) * 4];
                        c_acc[0] += p[0];
                        c_acc[1] += p[1];
                        c_acc[2] += p[2];
                        c_acc[3] += p[3];
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    c_acc[c] /= count;
                }
            } else {
                // Bilinear interpolation
                const double sx_f = (dx + 0.5) * scale_x - 0.5;
                const double sy_f = (dy + 0.5) * scale_y - 0.5;
                const int x0 = std::clamp(static_cast<int>(std::floor(sx_f)), 0, src_w - 1);
                const int y0 = std::clamp(static_cast<int>(std::floor(sy_f)), 0, src_h - 1);
                const int x1 = std::clamp(x0 + 1, 0, src_w - 1);
                const int y1 = std::clamp(y0 + 1, 0, src_h - 1);
                const double fx = std::clamp(sx_f - x0, 0.0, 1.0);
                const double fy = std::clamp(sy_f - y0, 0.0, 1.0);

                const uint8_t* p00 = &premul[(static_cast<size_t>(y0) * src_w + x0) * 4];
                const uint8_t* p10 = &premul[(static_cast<size_t>(y0) * src_w + x1) * 4];
                const uint8_t* p01 = &premul[(static_cast<size_t>(y1) * src_w + x0) * 4];
                const uint8_t* p11 = &premul[(static_cast<size_t>(y1) * src_w + x1) * 4];

                const double w00 = (1.0 - fx) * (1.0 - fy);
                const double w10 = fx * (1.0 - fy);
                const double w01 = (1.0 - fx) * fy;
                const double w11 = fx * fy;

                for (int c = 0; c < 4; ++c) {
                    c_acc[c] = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                }
            }

            uint8_t* dst = &out[(static_cast<size_t>(dy) * dst_w + dx) * 4];
            const uint8_t a = ClampU8(static_cast<int>(std::lround(c_acc[3])));
            // UpdateLayeredWindow requires B, G, R <= A in premultiplied BGRA
            dst[0] = std::min(a, ClampU8(static_cast<int>(std::lround(c_acc[0]))));
            dst[1] = std::min(a, ClampU8(static_cast<int>(std::lround(c_acc[1]))));
            dst[2] = std::min(a, ClampU8(static_cast<int>(std::lround(c_acc[2]))));
            dst[3] = a;
        }
    }

    return out;
}

GifStreamCompositor::GifStreamCompositor(int logical_w,
                                         int logical_h,
                                         size_t total_frame_count,
                                         int target_w,
                                         int target_h,
                                         size_t max_memory_bytes) {
    if (total_frame_count == 0 || logical_w <= 0 || logical_h <= 0 ||
        logical_w > kMaxCanvasDim || logical_h > kMaxCanvasDim) {
        return;
    }
    if (target_w <= 0) target_w = logical_w;
    if (target_h <= 0) target_h = logical_h;
    if (target_w > kMaxCanvasDim || target_h > kMaxCanvasDim) {
        return;
    }

    logical_w_ = logical_w;
    logical_h_ = logical_h;
    target_w_ = target_w;
    target_h_ = target_h;

    result_.logical_width = logical_w_;
    result_.logical_height = logical_h_;
    result_.target_width = target_w_;
    result_.target_height = target_h_;

    const size_t frame_bytes = static_cast<size_t>(target_w_) * target_h_ * 4;
    const size_t budget = std::max(frame_bytes, max_memory_bytes);
    const size_t max_kept_frames = std::max<size_t>(1, budget / std::max<size_t>(1, frame_bytes));
    stride_ = (total_frame_count > max_kept_frames)
                  ? (total_frame_count + max_kept_frames - 1) / max_kept_frames
                  : 1;

    result_.frames.reserve(std::min(total_frame_count, max_kept_frames));
    canvas_.assign(static_cast<size_t>(logical_w_) * logical_h_ * 4, 0);
    valid_ = true;
}

void GifStreamCompositor::PushFrame(const RawGifFrame& rf) {
    if (!valid_) return;

    if (rf.disposal == GifDisposal::RestorePrevious) {
        prev_canvas_ = canvas_;
    }

    // Composite sub-rect onto canvas
    if (rf.width > 0 && rf.height > 0 &&
        rf.bgra.size() >= static_cast<size_t>(rf.width) * rf.height * 4) {
        for (int sy = 0; sy < rf.height; ++sy) {
            const int cy = rf.top + sy;
            if (cy < 0 || cy >= logical_h_) continue;
            for (int sx = 0; sx < rf.width; ++sx) {
                const int cx = rf.left + sx;
                if (cx < 0 || cx >= logical_w_) continue;
                const uint8_t* src_px = &rf.bgra[(static_cast<size_t>(sy) * rf.width + sx) * 4];
                uint8_t* dst_px = &canvas_[(static_cast<size_t>(cy) * logical_w_ + cx) * 4];
                AlphaBlendOver(dst_px, src_px);
            }
        }
    }

    const int delay = NormalizeGifDelayMs(rf.delay_ms);
    if (frame_index_ % stride_ == 0 || result_.frames.empty()) {
        ComposedFrame cf;
        cf.width = target_w_;
        cf.height = target_h_;
        cf.delay_ms = delay;
        cf.pbgra = ResizeAndPremultiplyBgra(canvas_.data(), logical_w_, logical_h_, target_w_, target_h_);
        result_.frames.push_back(std::move(cf));
    } else {
        auto& prev_kept = result_.frames.back();
        prev_kept.delay_ms = std::clamp(prev_kept.delay_ms + delay, 20, 10000);
    }

    // Apply disposal after capturing this frame
    if (rf.disposal == GifDisposal::RestoreBackground) {
        const int x0 = std::max(0, rf.left);
        const int y0 = std::max(0, rf.top);
        const int x1 = std::min(logical_w_, rf.left + rf.width);
        const int y1 = std::min(logical_h_, rf.top + rf.height);
        for (int cy = y0; cy < y1; ++cy) {
            for (int cx = x0; cx < x1; ++cx) {
                uint8_t* px = &canvas_[(static_cast<size_t>(cy) * logical_w_ + cx) * 4];
                px[0] = px[1] = px[2] = px[3] = 0;
            }
        }
    } else if (rf.disposal == GifDisposal::RestorePrevious) {
        if (!prev_canvas_.empty()) {
            canvas_ = prev_canvas_;
        }
    }

    ++frame_index_;
}

AnimatedGif GifStreamCompositor::Finish() {
    valid_ = false;
    canvas_.clear();
    prev_canvas_.clear();
    return std::move(result_);
}

AnimatedGif ComposeGifFrames(int logical_w,
                             int logical_h,
                             const std::vector<RawGifFrame>& raw_frames,
                             int target_w,
                             int target_h,
                             size_t max_memory_bytes) {
    if (raw_frames.empty()) {
        return {};
    }
    if (logical_w <= 0) logical_w = raw_frames[0].width;
    if (logical_h <= 0) logical_h = raw_frames[0].height;

    GifStreamCompositor comp(logical_w, logical_h, raw_frames.size(), target_w, target_h, max_memory_bytes);
    if (!comp.IsValid()) {
        return {};
    }
    for (const RawGifFrame& rf : raw_frames) {
        comp.PushFrame(rf);
    }
    return comp.Finish();
}

}  // namespace core
