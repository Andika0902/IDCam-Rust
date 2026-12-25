#include "frame_ops.h"

#include <algorithm>
#include <cstring>
#ifdef IDCAM_RUST_PIXELS
#include "rust_pixels.h"
#endif

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define IDCAM_YUY2_SSE2 1
#endif

namespace idcam {

Rect FitRect(int srcW, int srcH, int dstW, int dstH)
{
    if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return Rect{0, 0, std::max(dstW, 0), std::max(dstH, 0)};

    int64_t w, h;
    if (static_cast<int64_t>(srcW) * dstH >= static_cast<int64_t>(srcH) * dstW)
    {
        // Dibatasi lebar kanvas.
        w = dstW;
        h = static_cast<int64_t>(dstW) * srcH / srcW;
    }
    else
    {
        h = dstH;
        w = static_cast<int64_t>(dstH) * srcW / srcH;
    }

    int fw = std::max(2, static_cast<int>(w) & ~1);
    int fh = std::max(2, static_cast<int>(h) & ~1);
    fw = std::min(fw, dstW & ~1);
    fh = std::min(fh, dstH & ~1);
    if (fw < 2) fw = dstW;
    if (fh < 2) fh = dstH;
    return Rect{((dstW - fw) / 2) & ~1, ((dstH - fh) / 2) & ~1, fw, fh};
}

size_t RowStride(PixelFormat format, int width)
{
    if (width <= 0) return 0;
    switch (format)
    {
        case PixelFormat::Yuy2: return static_cast<size_t>(width) * 2;
        case PixelFormat::Rgb24: return (static_cast<size_t>(width) * 3 + 3) & ~static_cast<size_t>(3);
    }
    return 0;
}

size_t ImageSize(PixelFormat format, int width, int height)
{
    if (height <= 0) return 0;
    return RowStride(format, width) * static_cast<size_t>(height);
}

void FillBgra(uint8_t* bgra, size_t pixels, uint8_t r, uint8_t g, uint8_t b)
{
    for (size_t i = 0; i < pixels; i++)
    {
        bgra[i * 4 + 0] = b;
        bgra[i * 4 + 1] = g;
        bgra[i * 4 + 2] = r;
        bgra[i * 4 + 3] = 255;
    }
}

void ScaleToCanvas(const uint8_t* src, int sw, int sh, uint8_t* canvas, int dw, int dh, std::vector<int>& scratch)
{
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;

    if (sw == dw && sh == dh)
    {
        std::memcpy(canvas, src, static_cast<size_t>(dw) * dh * 4);
        return;
    }

#ifdef IDCAM_RUST_PIXELS
    if (sw <= 8192 && sh <= 8192 && dw <= 8192 && dh <= 8192)
    {
        scratch.resize(static_cast<size_t>(dw) * 3);
        if (idcam_scale_bgra(src, static_cast<size_t>(sw) * sh * 4, sw, sh,
            canvas, static_cast<size_t>(dw) * dh * 4, dw, dh, scratch.data(), scratch.size())) return;
    }
#endif
    FillBgra(canvas, static_cast<size_t>(dw) * dh, 0, 0, 0);
    const Rect r = FitRect(sw, sh, dw, dh);

    // Tabel kolom: indeks sumber kiri, kanan, dan bobot (0..256) untuk tiap kolom tujuan.
    scratch.resize(static_cast<size_t>(r.w) * 3);
    int* xl = scratch.data();
    int* xr = xl + r.w;
    int* xw = xr + r.w;
    for (int x = 0; x < r.w; x++)
    {
        int64_t pos = ((2 * static_cast<int64_t>(x) + 1) * sw * 65536) / (2 * static_cast<int64_t>(r.w)) - 32768;
        pos = std::clamp<int64_t>(pos, 0, static_cast<int64_t>(sw - 1) * 65536);
        const int left = static_cast<int>(pos >> 16);
        xl[x] = left;
        xr[x] = std::min(left + 1, sw - 1);
        xw[x] = static_cast<int>((pos >> 8) & 0xFF);
    }

    for (int y = 0; y < r.h; y++)
    {
        int64_t pos = ((2 * static_cast<int64_t>(y) + 1) * sh * 65536) / (2 * static_cast<int64_t>(r.h)) - 32768;
        pos = std::clamp<int64_t>(pos, 0, static_cast<int64_t>(sh - 1) * 65536);
        const int top = static_cast<int>(pos >> 16);
        const int bottom = std::min(top + 1, sh - 1);
        const int wy = static_cast<int>((pos >> 8) & 0xFF);

        const uint8_t* rowTop = src + static_cast<size_t>(top) * sw * 4;
        const uint8_t* rowBottom = src + static_cast<size_t>(bottom) * sw * 4;
        uint8_t* out = canvas + (static_cast<size_t>(r.y + y) * dw + r.x) * 4;

        for (int x = 0; x < r.w; x++)
        {
            const int wx = xw[x];
            const uint8_t* a = rowTop + xl[x] * 4;
            const uint8_t* b = rowTop + xr[x] * 4;
            const uint8_t* c = rowBottom + xl[x] * 4;
            const uint8_t* d = rowBottom + xr[x] * 4;
            for (int k = 0; k < 3; k++)
            {
                const int upper = a[k] * (256 - wx) + b[k] * wx;
                const int lower = c[k] * (256 - wx) + d[k] * wx;
                out[x * 4 + k] = static_cast<uint8_t>((upper * (256 - wy) + lower * wy + 32768) >> 16);
            }
            out[x * 4 + 3] = 255;
        }
    }
}

namespace {

inline uint8_t Clamp8(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

inline int LumaOf(int r, int g, int b) { return ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16; }
inline int CbOf(int r, int g, int b) { return ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128; }
inline int CrOf(int r, int g, int b) { return ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128; }

}  // namespace

void ConvertBgra(PixelFormat format, const uint8_t* bgra, int w, int h, uint8_t* out)
{
    if (w <= 0 || h <= 0) return;
#ifdef IDCAM_RUST_PIXELS
    const uint32_t rustFormat = format == PixelFormat::Yuy2 ? 1u : 3u;
    if (idcam_convert_bgra(rustFormat, bgra, static_cast<size_t>(w) * h * 4,
        w, h, out, ImageSize(format, w, h))) return;
#endif

    if (format == PixelFormat::Yuy2)
    {
        const size_t stride = RowStride(format, w);
        for (int y = 0; y < h; y++)
        {
            const uint8_t* s = bgra + static_cast<size_t>(y) * w * 4;
            uint8_t* d = out + static_cast<size_t>(y) * stride;
            int x = 0;
#ifdef IDCAM_YUY2_SSE2
            // Dua piksel BGRA -> satu pasangan YUY2. Koefisien dan pembulatan
            // identik dengan jalur scalar; load 8 byte tidak membaca melewati baris.
            const __m128i coefY  = _mm_setr_epi16(25, 129, 66, 0, 25, 129, 66, 0);
            const __m128i coefCb = _mm_setr_epi16(112, -74, -38, 0, 112, -74, -38, 0);
            const __m128i coefCr = _mm_setr_epi16(-18, -94, 112, 0, -18, -94, 112, 0);
            const __m128i round128 = _mm_set1_epi32(128);
            const __m128i add16 = _mm_set1_epi32(16);
            const __m128i add128 = _mm_set1_epi32(128);
            const __m128i zero = _mm_setzero_si128();
            for (; x + 1 < w; x += 2)
            {
                const __m128i px = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(s));
                const __m128i pixels = _mm_unpacklo_epi8(px, zero);
                auto convert = [&](const __m128i coef, __m128i add, int values[2])
                {
                    const __m128i products = _mm_madd_epi16(pixels, coef);
                    const __m128i sums = _mm_add_epi32(
                        _mm_shuffle_epi32(products, _MM_SHUFFLE(2, 0, 2, 0)),
                        _mm_shuffle_epi32(products, _MM_SHUFFLE(3, 1, 3, 1)));
                    const __m128i result = _mm_add_epi32(_mm_srai_epi32(
                        _mm_add_epi32(sums, round128), 8), add);
                    values[0] = _mm_cvtsi128_si32(result);
                    values[1] = _mm_cvtsi128_si32(_mm_srli_si128(result, 4));
                };
                alignas(8) int yy[2], cb[2], cr[2];
                convert(coefY, add16, yy);
                convert(coefCb, add128, cb);
                convert(coefCr, add128, cr);
                d[0] = Clamp8(yy[0]);
                d[1] = Clamp8((cb[0] + cb[1] + 1) >> 1);
                d[2] = Clamp8(yy[1]);
                d[3] = Clamp8((cr[0] + cr[1] + 1) >> 1);
                s += 8;
                d += 4;
            }
#endif
            for (; x + 1 < w; x += 2)
            {
                const int b0 = s[0], g0 = s[1], r0 = s[2];
                const int b1 = s[4], g1 = s[5], r1 = s[6];
                d[0] = Clamp8(LumaOf(r0, g0, b0));
                d[1] = Clamp8((CbOf(r0, g0, b0) + CbOf(r1, g1, b1) + 1) >> 1);
                d[2] = Clamp8(LumaOf(r1, g1, b1));
                d[3] = Clamp8((CrOf(r0, g0, b0) + CrOf(r1, g1, b1) + 1) >> 1);
                s += 8;
                d += 4;
            }
        }
        return;
    }

    // Rgb24: bawah ke atas, B G R.
    const size_t stride = RowStride(format, w);
    for (int y = 0; y < h; y++)
    {
        const uint8_t* s = bgra + static_cast<size_t>(y) * w * 4;
        uint8_t* d = out + static_cast<size_t>(h - 1 - y) * stride;
        for (int x = 0; x < w; x++)
        {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            s += 4;
            d += 3;
        }
        // Padding baris dibersihkan agar isinya tidak acak.
        const size_t used = static_cast<size_t>(w) * 3;
        if (stride > used) std::memset(out + static_cast<size_t>(h - 1 - y) * stride + used, 0, stride - used);
    }
}

}  // namespace idcam
