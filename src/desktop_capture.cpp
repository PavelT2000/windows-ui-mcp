#include "desktop_internal.h"

#include <algorithm>
#include <vector>
#include <wincodec.h>
#include <wincrypt.h>

namespace desktop_detail {
namespace {

struct ScreenBitmap {
    HDC screen = GetDC(nullptr);
    HDC memory = screen ? CreateCompatibleDC(screen) : nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;

    ~ScreenBitmap() {
        if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        if (screen) ReleaseDC(nullptr, screen);
    }
};

}  // namespace

SIZE image_dimensions(const RECT& rect) {
    constexpr LONG max_side = 1600;
    const LONG width = rect.right - rect.left;
    const LONG height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) throw std::runtime_error("The capture area is empty.");
    const LONG longest = std::max(width, height);
    if (longest <= max_side) return {width, height};
    const auto scaled = [longest](LONG extent) {
        return std::max(1L, static_cast<LONG>((std::int64_t(extent) * max_side + longest / 2) / longest));
    };
    return {scaled(width), scaled(height)};
}

std::string capture_png(const RECT& rect, SIZE image) {
    const auto width = static_cast<UINT>(rect.right - rect.left);
    const auto height = static_cast<UINT>(rect.bottom - rect.top);
    if (std::uint64_t(width) * height > 10'000'000) {
        throw std::runtime_error("The capture area is too large. Select one monitor or observe a smaller window.");
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    ScreenBitmap dc;
    if (!dc.memory) throw std::runtime_error("Unable to create the screen capture context.");
    void* raw_pixels = nullptr;
    dc.bitmap = CreateDIBSection(dc.screen, &info, DIB_RGB_COLORS, &raw_pixels, nullptr, 0);
    if (!dc.bitmap || !raw_pixels) throw std::runtime_error("Unable to allocate the capture bitmap.");
    dc.previous = SelectObject(dc.memory, dc.bitmap);
    if (!dc.previous || dc.previous == HGDI_ERROR ||
        !BitBlt(dc.memory, 0, 0, width, height, dc.screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT) ||
        !GdiFlush()) {
        throw std::runtime_error("Screen capture failed.");
    }
    auto* pixels = static_cast<BYTE*>(raw_pixels);
    const UINT stride = width * 4;
    const UINT size = stride * height;
    // BitBlt не задаёт альфа-канал для DIB, а PNG с форматом BGRA его использует.
    for (UINT i = 3; i < size; i += 4) pixels[i] = 255;

    const auto factory = create_com<IWICImagingFactory>(CLSID_WICImagingFactory);
    ComPtr<IStream> stream;
    IStream* raw_stream = nullptr;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &raw_stream), "CreateStreamOnHGlobal");
    stream.attach(raw_stream);

    ComPtr<IWICBitmapEncoder> encoder;
    IWICBitmapEncoder* raw_encoder = nullptr;
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &raw_encoder), "Create PNG encoder");
    encoder.attach(raw_encoder);
    check(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache), "Initialize PNG encoder");

    ComPtr<IWICBitmapFrameEncode> frame;
    IWICBitmapFrameEncode* raw_frame = nullptr;
    check(encoder->CreateNewFrame(&raw_frame, nullptr), "Create PNG frame");
    frame.attach(raw_frame);
    check(frame->Initialize(nullptr), "Initialize PNG frame");
    check(frame->SetSize(image.cx, image.cy), "Set PNG dimensions");
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format), "Set PNG pixel format");
    if (!IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
        throw std::runtime_error("WIC did not accept BGRA pixels.");
    }
    if (image.cx == static_cast<LONG>(width) && image.cy == static_cast<LONG>(height)) {
        check(frame->WritePixels(height, stride, size, pixels), "Write PNG pixels");
    } else {
        ComPtr<IWICBitmap> bitmap;
        IWICBitmap* raw_bitmap = nullptr;
        check(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA,
                                              stride, size, pixels, &raw_bitmap), "Read captured pixels");
        bitmap.attach(raw_bitmap);
        ComPtr<IWICBitmapScaler> scaler;
        IWICBitmapScaler* raw_scaler = nullptr;
        check(factory->CreateBitmapScaler(&raw_scaler), "Create PNG scaler");
        scaler.attach(raw_scaler);
        check(scaler->Initialize(bitmap.get(), image.cx, image.cy, WICBitmapInterpolationModeFant), "Scale PNG");
        check(frame->WriteSource(scaler.get(), nullptr), "Write scaled PNG");
    }
    check(frame->Commit(), "Commit PNG frame");
    check(encoder->Commit(), "Commit PNG encoder");

    STATSTG stat{};
    check(stream->Stat(&stat, STATFLAG_NONAME), "Read PNG length");
    if (stat.cbSize.QuadPart == 0 || stat.cbSize.QuadPart > 8'000'000) {
        throw std::runtime_error("PNG is empty or exceeds 8 MB. Select one monitor or observe a smaller window.");
    }
    std::vector<BYTE> png(static_cast<std::size_t>(stat.cbSize.QuadPart));
    LARGE_INTEGER start{};
    check(stream->Seek(start, STREAM_SEEK_SET, nullptr), "Seek to PNG start");
    ULONG received = 0;
    check(stream->Read(png.data(), static_cast<ULONG>(png.size()), &received), "Read PNG");
    if (received != png.size()) throw std::runtime_error("PNG stream was incomplete.");

    const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD length = 0;
    if (!CryptBinaryToStringA(png.data(), received, flags, nullptr, &length)) {
        throw std::runtime_error("Unable to size the Base64 image.");
    }
    std::string base64(length, '\0');
    if (!CryptBinaryToStringA(png.data(), received, flags, base64.data(), &length)) {
        throw std::runtime_error("Unable to encode the Base64 image.");
    }
    base64.resize(length);
    return base64;
}

}  // namespace desktop_detail
