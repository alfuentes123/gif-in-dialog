#pragma once

#include <string>

#include "core/gif_compositor.h"

namespace win {

bool ProbeGifDimensionsWithWic(const std::wstring& path, int& out_w, int& out_h);

bool LoadGifWithWic(const std::wstring& path,
                    int target_w,
                    int target_h,
                    core::AnimatedGif& out_gif);

}  // namespace win
