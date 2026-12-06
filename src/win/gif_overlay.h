#pragma once

#include <windows.h>

#include "core/dialog_classifier.h"
#include "core/gif_compositor.h"

namespace win {

class GifOverlayWindow {
public:
    GifOverlayWindow() = default;
    ~GifOverlayWindow();

    GifOverlayWindow(const GifOverlayWindow&) = delete;
    GifOverlayWindow& operator=(const GifOverlayWindow&) = delete;

    static bool RegisterWindowClass(HINSTANCE instance);

    bool CreateAndShow(HINSTANCE instance,
                       core::AnimatedGif gif,
                       const core::Rect& placement_rect,
                       HWND target_hwnd);

    void MoveTo(const core::Rect& placement_rect);
    void SyncZOrder(HWND target_hwnd);

    int GifWidth() const { return gif_.target_width; }
    int GifHeight() const { return gif_.target_height; }
    HWND Hwnd() const { return hwnd_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void RenderCurrentFrame();
    void ScheduleNextFrame();
    void Cleanup();

    static constexpr UINT_PTR kFrameTimerId = 1;

    HWND hwnd_ = nullptr;
    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ old_bmp_ = nullptr;
    void* dib_bits_ = nullptr;

    core::AnimatedGif gif_;
    size_t current_frame_ = 0;
    POINT pos_{0, 0};
    SIZE size_{0, 0};
    bool is_hidden_ = false;
};

}  // namespace win
