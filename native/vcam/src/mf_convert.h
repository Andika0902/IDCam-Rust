// Konversi kanvas BGRA ke format keluaran Media Foundation (NV12, YUY2, RGB32). Murni.
// Matriks BT.601 rentang terbatas, sama dengan konversi YUY2 DirectShow (frame_ops.cpp), supaya warna kedua backend identik.
#pragma once

#include <cstdint>

#include "mf_format.h"

namespace idcam::mf {

/// bgra: w*h*4 byte atas-ke-bawah. out: FrameBytes(pixel, w, h) byte. w dan h harus genap dan > 0.
void ConvertCanvas(Pixel pixel, const uint8_t* bgra, int w, int h, uint8_t* out);

}  // namespace idcam::mf
