#include "win/gif_overlay.h"

#include <cstring>

namespace win {

namespace {

constexpr wchar_t kOverlayClassName[] = L"GifInDialogOverlayClass";

bool HasExStyle(HWND hwnd, LONG_PTR flag) {
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & flag) != 0;
}

}  // namespace

bool GifOverlayWindow::RegisterWindowClass(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GifOverlayWindow::WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kOverlayClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

GifOverlayWindow::~GifOverlayWindow() {
    Cleanup();
}

void GifOverlayWindow::Cleanup() {
    if (hwnd_) {
        KillTimer(hwnd_, kFrameTimerId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (mem_dc_) {
        if (old_bmp_) {
            SelectObject(mem_dc_, old_bmp_);
            old_bmp_ = nullptr;
        }
        if (dib_) {
            DeleteObject(dib_);
            dib_ = nullptr;
        }
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    } else if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    dib_bits_ = nullptr;
    gif_.frames.clear();
}

bool GifOverlayWindow::CreateAndShow(HINSTANCE instance,
                                     core::AnimatedGif gif,
                                     const core::Rect& placement_rect,
                                     HWND target_hwnd) {
    Cleanup();
    if (gif.frames.empty() || gif.target_width <= 0 || gif.target_height <= 0) {
        return false;
    }

    gif_ = std::move(gif);
    current_frame_ = 0;
    pos_ = {placement_rect.left, placement_rect.top};
    size_ = {gif_.target_width, gif_.target_height};

    // Allocate one 32bpp top-down DIB section reused across all animation frames
    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) {
        Cleanup();
        return false;
    }
    mem_dc_ = CreateCompatibleDC(screen_dc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size_.cx;
    bmi.bmiHeader.biHeight = -size_.cy;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    dib_ = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &dib_bits_, nullptr, 0);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc_ || !dib_ || !dib_bits_) {
        Cleanup();
        return false;
    }
    old_bmp_ = SelectObject(mem_dc_, dib_);

    const DWORD ex_style =
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    hwnd_ = CreateWindowExW(ex_style, kOverlayClassName, L"", WS_POPUP,
                            pos_.x, pos_.y, size_.cx, size_.cy,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) {
        Cleanup();
        return false;
    }

    RenderCurrentFrame();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    is_hidden_ = false;
    SyncZOrder(target_hwnd);

    if (gif_.frames.size() > 1) {
        ScheduleNextFrame();
    }
    return true;
}

void GifOverlayWindow::RenderCurrentFrame() {
    if (!hwnd_ || !mem_dc_ || !dib_bits_ || gif_.frames.empty()) {
        return;
    }
    const auto& frame = gif_.frames[current_frame_];
    const size_t expected = static_cast<size_t>(size_.cx) * size_.cy * 4;
    if (frame.pbgra.size() == expected) {
        std::memcpy(dib_bits_, frame.pbgra.data(), expected);
    }

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return;

    POINT src{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, screen_dc, &pos_, &size_, mem_dc_, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen_dc);
}

void GifOverlayWindow::ScheduleNextFrame() {
    if (!hwnd_ || gif_.frames.size() <= 1) return;
    const UINT delay = static_cast<UINT>(gif_.frames[current_frame_].delay_ms);
    SetTimer(hwnd_, kFrameTimerId, delay, nullptr);
}

void GifOverlayWindow::MoveTo(const core::Rect& placement_rect) {
    if (!hwnd_) return;
    if (pos_.x == placement_rect.left && pos_.y == placement_rect.top) {
        return;
    }
    pos_ = {placement_rect.left, placement_rect.top};
    SetWindowPos(hwnd_, nullptr, pos_.x, pos_.y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void GifOverlayWindow::SyncZOrder(HWND target_hwnd) {
    if (!hwnd_) return;

    if (target_hwnd != nullptr) {
        if (!IsWindow(target_hwnd) || !IsWindowVisible(target_hwnd) || IsIconic(target_hwnd)) {
            if (!is_hidden_) {
                KillTimer(hwnd_, kFrameTimerId);
                ShowWindow(hwnd_, SW_HIDE);
                is_hidden_ = true;
            }
            return;
        }
        HWND root_owner = GetAncestor(target_hwnd, GA_ROOTOWNER);
        if (root_owner && IsIconic(root_owner)) {
            if (!is_hidden_) {
                KillTimer(hwnd_, kFrameTimerId);
                ShowWindow(hwnd_, SW_HIDE);
                is_hidden_ = true;
            }
            return;
        }
    }

    const bool was_hidden = is_hidden_;
    const UINT show_flag = was_hidden ? SWP_SHOWWINDOW : 0;
    is_hidden_ = false;
    if (was_hidden && gif_.frames.size() > 1) {
        RenderCurrentFrame();
        ScheduleNextFrame();
    }

    if (target_hwnd == nullptr || HasExStyle(target_hwnd, WS_EX_TOPMOST)) {
        if (!HasExStyle(hwnd_, WS_EX_TOPMOST) || show_flag) {
            SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | show_flag);
        }
        return;
    }

    if (HasExStyle(hwnd_, WS_EX_TOPMOST)) {
        SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    HWND prev = GetWindow(target_hwnd, GW_HWNDPREV);
    if (prev == hwnd_) {
        if (show_flag) {
            SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | show_flag);
        }
        return;
    }

    HWND insert_after = HWND_TOP;
    if (prev && !HasExStyle(prev, WS_EX_TOPMOST)) {
        insert_after = prev;
    }
    SetWindowPos(hwnd_, insert_after, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | show_flag);
}

LRESULT CALLBACK GifOverlayWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GifOverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<GifOverlayWindow*>(cs->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<GifOverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT GifOverlayWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kFrameTimerId && gif_.frames.size() > 1) {
                current_frame_ = (current_frame_ + 1) % gif_.frames.size();
                RenderCurrentFrame();
                ScheduleNextFrame();
                return 0;
            }
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_DESTROY:
            KillTimer(hwnd, kFrameTimerId);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace win
