#include "slate.h"

#ifdef IDCAM_RUST_PIXELS
#include <limits>
extern "C" int32_t idcam_build_slate(int32_t width, int32_t height, uint8_t* dst, size_t len);
namespace idcam {
void BuildNoSignalSlate(int width, int height, std::vector<uint8_t>& bgra)
{
    if (width <= 0 || height <= 0 ||
        static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / static_cast<size_t>(height)) {
        bgra.clear();
        return;
    }
    bgra.resize(static_cast<size_t>(width) * height * 4);
    if (!idcam_build_slate(width, height, bgra.data(), bgra.size())) bgra.clear();
}
} // namespace idcam
#else
#include <windows.h>

#include <cstring>

#include "frame_ops.h"

namespace idcam {

namespace {

void DrawCentered(HDC dc, const wchar_t* text, int centerY, int width, int fontHeight, COLORREF color, int weight)
{
    HFONT font = CreateFontW(-fontHeight, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (font == nullptr) return;
    HGDIOBJ previous = SelectObject(dc, font);
    SetTextColor(dc, color);
    RECT rc{0, centerY - fontHeight, width, centerY + fontHeight};
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, previous);
    DeleteObject(font);
}

}  // namespace

void BuildNoSignalSlate(int width, int height, std::vector<uint8_t>& bgra)
{
    if (width <= 0 || height <= 0) { bgra.clear(); return; }
    const size_t pixels = static_cast<size_t>(width) * height;
    bgra.assign(pixels * 4, 0);
    FillBgra(bgra.data(), pixels, 0x22, 0x28, 0x31);   // #222831 (palet gelap IDCam)

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;   // atas ke bawah
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    HDC dc = CreateCompatibleDC(nullptr);
    if (dc == nullptr) return;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr || bits == nullptr)
    {
        if (bitmap != nullptr) DeleteObject(bitmap);
        DeleteDC(dc);
        return;
    }

    HGDIOBJ previous = SelectObject(dc, bitmap);
    memcpy(bits, bgra.data(), bgra.size());
    SetBkMode(dc, TRANSPARENT);

    const int title = height / 11;
    const int subtitle = height / 24;
    DrawCentered(dc, L"IDCam Virtual Camera", height * 45 / 100, width, title, RGB(0xEE, 0xEE, 0xEE), FW_SEMIBOLD);

    // Garis aksen teal di bawah judul.
    HBRUSH accent = CreateSolidBrush(RGB(0x00, 0xAD, 0xB5));
    if (accent != nullptr)
    {
        const int barWidth = width / 8;
        RECT bar{(width - barWidth) / 2, height * 45 / 100 + title, (width + barWidth) / 2, height * 45 / 100 + title + (height / 180 > 2 ? height / 180 : 2)};
        FillRect(dc, &bar, accent);
        DeleteObject(accent);
    }

    DrawCentered(dc, L"Menunggu kamera dari IDCam. Nyalakan kamera di aplikasi IDCam.", height * 45 / 100 + title * 2, width, subtitle,
                 RGB(0x9A, 0xA4, 0xB0), FW_NORMAL);

    GdiFlush();
    memcpy(bgra.data(), bits, bgra.size());
    for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 255;   // GDI tidak mengisi alfa

    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

}  // namespace idcam
#endif
