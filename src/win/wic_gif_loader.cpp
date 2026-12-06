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

bool LoadGifWithWic(const std::wstring& path,
                    int target_w,
                    int target_h,
                    core::AnimatedGif& out_gif) {
    IWICImagingFactory* factory = CreateWicFactory();
    if (!factory) return false;

    IWICBitmapDecoder* decoder = nullptr;
    HRESULT hr = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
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
    if (logical_w <= 0 || logical_h <= 0) {
        decoder->Release();
        factory->Release();
        return false;
    }

    std::vector<core::RawGifFrame> raw_frames;
    raw_frames.reserve(frame_count);

    for (UINT i = 0; i < frame_count; ++i) {
        IWICBitmapFrameDecode* frame = nullptr;
        if (FAILED(decoder->GetFrame(i, &frame)) || !frame) {
            continue;
        }

        UINT fw = 0, fh = 0;
        frame->GetSize(&fw, &fh);

        core::RawGifFrame rf;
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
            if (SUCCEEDED(hr) && fw > 0 && fh > 0) {
                const UINT stride = fw * 4;
                rf.bgra.resize(static_cast<size_t>(stride) * fh);
                if (SUCCEEDED(conv->CopyPixels(nullptr, stride,
                                               static_cast<UINT>(rf.bgra.size()),
                                               rf.bgra.data()))) {
                    raw_frames.push_back(std::move(rf));
                }
            }
            conv->Release();
        }
        frame->Release();
    }

    decoder->Release();
    factory->Release();

    if (raw_frames.empty()) {
        return false;
    }

    out_gif = core::ComposeGifFrames(logical_w, logical_h, raw_frames, target_w, target_h);
    return !out_gif.frames.empty();
}

}  // namespace win
