#include "win/wic_gif_loader.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <vector>

namespace win {

namespace {

IWICImagingFactory* CreateWicFactory() {
    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWICImagingFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IWICImagingFactory, reinterpret_cast<void**>(&factory));
    }
    return SUCCEEDED(hr) ? factory : nullptr;
}

bool ReadMetadataUInt(IWICMetadataQueryReader* reader, const wchar_t* name, int& out_val) {
    if (!reader) return false;
    PROPVARIANT prop;
    PropVariantInit(&prop);
    const HRESULT hr = reader->GetMetadataByName(name, &prop);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        if (prop.vt == VT_UI2) {
            out_val = prop.uiVal;
            ok = true;
        } else if (prop.vt == VT_UI1) {
            out_val = prop.bVal;
            ok = true;
        } else if (prop.vt == VT_UI4) {
            out_val = static_cast<int>(prop.ulVal);
            ok = true;
        } else if (prop.vt == VT_I4) {
            out_val = prop.lVal;
            ok = true;
        }
    }
    PropVariantClear(&prop);
    return ok;
}

void QueryLogicalDimensions(IWICBitmapDecoder* decoder, int& out_w, int& out_h) {
    out_w = 0;
    out_h = 0;
    IWICMetadataQueryReader* global_meta = nullptr;
    if (SUCCEEDED(decoder->GetMetadataQueryReader(&global_meta)) && global_meta) {
        ReadMetadataUInt(global_meta, L"/logscrdesc/Width", out_w);
        ReadMetadataUInt(global_meta, L"/logscrdesc/Height", out_h);
        global_meta->Release();
    }
    if (out_w <= 0 || out_h <= 0) {
        IWICBitmapFrameDecode* frame0 = nullptr;
        if (SUCCEEDED(decoder->GetFrame(0, &frame0)) && frame0) {
            UINT fw = 0, fh = 0;
            if (SUCCEEDED(frame0->GetSize(&fw, &fh))) {
                if (out_w <= 0) out_w = static_cast<int>(fw);
                if (out_h <= 0) out_h = static_cast<int>(fh);
            }
            frame0->Release();
        }
    }
}

}  // namespace

bool ProbeGifDimensionsWithWic(const std::wstring& path, int& out_w, int& out_h) {
    out_w = 0;
    out_h = 0;
    IWICImagingFactory* factory = CreateWicFactory();
    if (!factory) return false;

    IWICBitmapDecoder* decoder = nullptr;
    HRESULT hr = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || !decoder) {
        factory->Release();
        return false;
    }

    UINT count = 0;
    if (SUCCEEDED(decoder->GetFrameCount(&count)) && count > 0) {
        QueryLogicalDimensions(decoder, out_w, out_h);
    }

    decoder->Release();
    factory->Release();
    return out_w > 0 && out_h > 0;
}

bool LoadGifWithWicSized(
    const std::wstring& path,
    const std::function<void(int logical_w, int logical_h, int& target_w, int& target_h)>& size_fn,
    core::AnimatedGif& out_gif,
    const std::atomic<bool>* cancel) {
    constexpr UINT kMaxFrameDim = 8192;
    if (cancel && cancel->load(std::memory_order_acquire)) {
        return false;
    }

    IWICImagingFactory* factory = CreateWicFactory();
    if (!factory) return false;

    IWICBitmapDecoder* decoder = nullptr;
    HRESULT hr = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || !decoder) {
        factory->Release();
        return false;
    }

    UINT frame_count = 0;
    if (FAILED(decoder->GetFrameCount(&frame_count)) || frame_count == 0) {
        decoder->Release();
        factory->Release();
        return false;
    }

    int logical_w = 0;
    int logical_h = 0;
    QueryLogicalDimensions(decoder, logical_w, logical_h);
    if (logical_w <= 0 || logical_h <= 0 ||
        logical_w > static_cast<int>(kMaxFrameDim) || logical_h > static_cast<int>(kMaxFrameDim)) {
        decoder->Release();
        factory->Release();
        return false;
    }

    int target_w = logical_w;
    int target_h = logical_h;
    if (size_fn) {
        size_fn(logical_w, logical_h, target_w, target_h);
    }

    core::GifStreamCompositor compositor(logical_w, logical_h, frame_count, target_w, target_h);
    if (!compositor.IsValid()) {
        decoder->Release();
        factory->Release();
        return false;
    }

    // Reuse a single frame pixel buffer across iterations to cap peak memory
    core::RawGifFrame rf;
    for (UINT i = 0; i < frame_count; ++i) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
            decoder->Release();
            factory->Release();
            return false;
        }
        IWICBitmapFrameDecode* frame = nullptr;
        if (FAILED(decoder->GetFrame(i, &frame)) || !frame) {
            continue;
        }

        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0 ||
            fw > kMaxFrameDim || fh > kMaxFrameDim) {
            frame->Release();
            continue;
        }

        rf.left = 0;
        rf.top = 0;
        rf.width = static_cast<int>(fw);
        rf.height = static_cast<int>(fh);
        rf.delay_ms = 100;
        rf.disposal = core::GifDisposal::Unspecified;

        IWICMetadataQueryReader* meta = nullptr;
        if (SUCCEEDED(frame->GetMetadataQueryReader(&meta)) && meta) {
            int val = 0;
            if (ReadMetadataUInt(meta, L"/imgdesc/Left", val)) rf.left = val;
            if (ReadMetadataUInt(meta, L"/imgdesc/Top", val)) rf.top = val;
            if (ReadMetadataUInt(meta, L"/grctlext/Delay", val)) rf.delay_ms = val * 10;
            if (ReadMetadataUInt(meta, L"/grctlext/Disposal", val)) {
                if (val >= 0 && val <= 3) {
                    rf.disposal = static_cast<core::GifDisposal>(val);
                }
            }
            meta->Release();
        }

        IWICFormatConverter* conv = nullptr;
        if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
            hr = conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                  WICBitmapDitherTypeNone, nullptr, 0.0,
                                  WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(hr)) {
                const UINT stride = fw * 4;
                const size_t byte_count = static_cast<size_t>(stride) * fh;
                rf.bgra.resize(byte_count);
                if (SUCCEEDED(conv->CopyPixels(nullptr, stride,
                                               static_cast<UINT>(byte_count),
                                               rf.bgra.data()))) {
                    compositor.PushFrame(rf);
                }
            }
            conv->Release();
        }
        frame->Release();
    }

    decoder->Release();
    factory->Release();

    out_gif = compositor.Finish();
    return !out_gif.frames.empty();
}

bool LoadGifWithWic(const std::wstring& path,
                    int target_w,
                    int target_h,
                    core::AnimatedGif& out_gif) {
    return LoadGifWithWicSized(
        path,
        [target_w, target_h](int, int, int& tw, int& th) {
            tw = target_w;
            th = target_h;
        },
        out_gif);
}

}  // namespace win
