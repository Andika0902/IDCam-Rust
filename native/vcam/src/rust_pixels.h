#pragma once
#include <cstddef>
#include <cstdint>

// 0 = NV12, 1 = YUY2, 2 = RGB32, 3 = bottom-up RGB24.
extern "C" int32_t idcam_convert_bgra(uint32_t format, const uint8_t* src,
    size_t src_len, size_t width, size_t height, uint8_t* dst, size_t dst_len);
extern "C" int32_t idcam_scale_bgra(const uint8_t* src, size_t src_len,
    size_t sw, size_t sh, uint8_t* dst, size_t dst_len, size_t dw, size_t dh,
    int32_t* scratch, size_t scratch_len);
struct IdcamDsMode { uint32_t pixel, width, height, fps; };
extern "C" int32_t idcam_ds_mode_at(size_t index, IdcamDsMode* out);
extern "C" int32_t idcam_ds_find_mode(uint32_t pixel, uint32_t width, uint32_t height, int64_t interval);
