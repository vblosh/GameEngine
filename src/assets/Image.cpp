#include "AssetsInternal.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <limits>
#include <stdexcept>

namespace ge {
namespace {
using Microsoft::WRL::ComPtr;

void check(HRESULT result, const char* message) {
    if (FAILED(result)) throw std::runtime_error(message);
}

class ComApartment {
    bool initialized;

public:
    ComApartment() : initialized(false) {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (result == RPC_E_CHANGED_MODE) return;
        check(result, "Cannot initialize COM for image decoding");
        initialized = true;
    }

    ~ComApartment() {
        if (initialized) CoUninitialize();
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
};

template<class Open>
Image readImage(Open open) {
    const ComApartment com;
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(factory.GetAddressOf())), "Cannot create WIC image decoder");
    auto decoder = open(*factory.Get());
    GUID format{};
    check(decoder->GetContainerFormat(&format), "Cannot identify image format");
    if (format != GUID_ContainerFormatPng && format != GUID_ContainerFormatJpeg) {
        throw std::runtime_error("Expected a PNG or JPEG image");
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0, frame.GetAddressOf()), "Image has no readable frame");
    Image image;
    check(frame->GetSize(&image.width, &image.height), "Cannot determine image dimensions");
    constexpr auto maxWicBytes = (std::numeric_limits<UINT>::max)();
    if (image.width == 0 || image.height == 0 || image.width > maxWicBytes / 4 ||
        image.height > maxWicBytes / (image.width * 4)) {
        throw std::runtime_error("Invalid image dimensions");
    }
    const UINT stride = image.width * 4;
    const UINT size = stride * image.height;
    ComPtr<IWICFormatConverter> convert;
    check(factory->CreateFormatConverter(convert.GetAddressOf()), "Cannot create WIC color converter");
    check(convert->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                             nullptr, 0.0, WICBitmapPaletteTypeCustom), "Cannot convert image to RGBA");
    image.rgba.resize(size);
    check(convert->CopyPixels(nullptr, stride, size, image.rgba.data()), "Cannot read image pixels");
    return image;
}
}

Image loadImage(const Path& file) {
    try {
        return readImage([&](IWICImagingFactory& factory) {
            ComPtr<IWICBitmapDecoder> decoder;
            check(factory.CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                    decoder.GetAddressOf()), "Cannot open image");
            return decoder;
        });
    } catch (const std::exception& error) {
        throw std::runtime_error(file.string() + ": " + error.what());
    }
}

Image assets::decodeImage(std::span<const uint8_t> bytes) {
    if (bytes.empty() || bytes.size() > (std::numeric_limits<DWORD>::max)()) {
        throw std::runtime_error("Invalid embedded image length");
    }
    return readImage([&](IWICImagingFactory& factory) {
        ComPtr<IWICStream> stream;
        check(factory.CreateStream(stream.GetAddressOf()), "Cannot create embedded image stream");
        // WIC accepts a mutable address but only reads this stream.
        check(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size())),
              "Cannot initialize embedded image stream");
        ComPtr<IWICBitmapDecoder> decoder;
        check(factory.CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                               decoder.GetAddressOf()), "Cannot open embedded image");
        return decoder;
    });
}
}
