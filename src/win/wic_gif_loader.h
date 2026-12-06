#pragma once

#include <atomic>
#include <functional>
#include <string>

#include "core/gif_compositor.h"

namespace win {

bool ProbeGifDimensionsWithWic(const std::wstring& path, int& out_w, int& out_h);

bool LoadGifWithWic(const std::wstring& path,
                    int target_w,
                    int target_h,
                    core::AnimatedGif& out_gif);

bool LoadGifWithWicSized(
    const std::wstring& path,
    const std::function<void(int logical_w, int logical_h, int& target_w, int& target_h)>& size_fn,
    core::AnimatedGif& out_gif,
    const std::atomic<bool>* cancel = nullptr);

}  // namespace win
