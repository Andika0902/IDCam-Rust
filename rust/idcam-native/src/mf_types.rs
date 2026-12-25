//! Media Foundation media-type negotiation shared with the camera source.
use idcam_vcam::{
    modes::media_foundation_modes,
    pixels::{frame_bytes, PixelFormat},
};
use std::ffi::c_void;
use windows::{
    core::{Interface, GUID},
    Win32::Media::MediaFoundation::*,
};

fn subtype(pixel: PixelFormat) -> Option<GUID> {
    match pixel {
        PixelFormat::Nv12 => Some(MFVideoFormat_NV12),
        PixelFormat::Yuy2 => Some(MFVideoFormat_YUY2),
        PixelFormat::Rgb32 => Some(MFVideoFormat_RGB32),
        PixelFormat::Rgb24BottomUp => None,
    }
}

fn pair(high: u32, low: u32) -> u64 {
    (u64::from(high) << 32) | u64::from(low)
}

/// Create an owned IMFMediaType for an advertised mode. The caller releases it.
///
/// # Safety
/// `out` must point to writable storage for a COM pointer.
#[no_mangle]
pub unsafe extern "system" fn idcam_mf_make_type(index: usize, out: *mut *mut c_void) -> i32 {
    if out.is_null() {
        return 0x8000_4003u32 as i32;
    }
    *out = std::ptr::null_mut();
    let Some(mode) = media_foundation_modes().nth(index) else {
        return 0x8007_0057u32 as i32;
    };
    let Some(subtype) = subtype(mode.pixel) else {
        return 0x8007_0057u32 as i32;
    };
    let Some(bytes) = frame_bytes(mode.pixel, mode.width, mode.height) else {
        return 0x8007_0057u32 as i32;
    };
    let stride = mode.width
        * match mode.pixel {
            PixelFormat::Nv12 => 1,
            PixelFormat::Yuy2 => 2,
            _ => 4,
        };
    let yuv = mode.pixel != PixelFormat::Rgb32;
    let result = (|| -> windows::core::Result<IMFMediaType> {
        let t = MFCreateMediaType()?;
        t.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
        t.SetGUID(&MF_MT_SUBTYPE, &subtype)?;
        t.SetUINT32(&MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive.0 as u32)?;
        t.SetUINT64(
            &MF_MT_FRAME_SIZE,
            pair(mode.width as u32, mode.height as u32),
        )?;
        for key in [
            MF_MT_FRAME_RATE,
            MF_MT_FRAME_RATE_RANGE_MIN,
            MF_MT_FRAME_RATE_RANGE_MAX,
        ] {
            t.SetUINT64(&key, pair(mode.fps, 1))?;
        }
        t.SetUINT64(&MF_MT_PIXEL_ASPECT_RATIO, pair(1, 1))?;
        t.SetUINT32(&MF_MT_ALL_SAMPLES_INDEPENDENT, 1)?;
        t.SetUINT32(&MF_MT_FIXED_SIZE_SAMPLES, 1)?;
        t.SetUINT32(&MF_MT_SAMPLE_SIZE, bytes as u32)?;
        t.SetUINT32(&MF_MT_DEFAULT_STRIDE, stride as u32)?;
        t.SetUINT32(
            &MF_MT_AVG_BITRATE,
            (bytes as u64 * 8 * u64::from(mode.fps)).min(u32::MAX as u64) as u32,
        )?;
        t.SetUINT32(
            &MF_MT_VIDEO_NOMINAL_RANGE,
            if yuv {
                MFNominalRange_16_235.0
            } else {
                MFNominalRange_0_255.0
            } as u32,
        )?;
        if yuv {
            t.SetUINT32(&MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601.0 as u32)?;
            t.SetUINT32(&MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_SMPTE170M.0 as u32)?;
        }
        Ok(t)
    })();
    match result {
        Ok(t) => {
            *out = t.into_raw();
            0
        }
        Err(error) => error.code().0,
    }
}

/// Find the advertised mode corresponding to a borrowed IMFMediaType.
///
/// # Safety
/// `raw` must be null or a live IMFMediaType pointer for this call.
#[no_mangle]
pub unsafe extern "system" fn idcam_mf_type_index(raw: *mut c_void) -> i32 {
    let Some(t) = IMFMediaType::from_raw_borrowed(&raw) else {
        return -1;
    };
    if t.GetGUID(&MF_MT_MAJOR_TYPE).ok() != Some(MFMediaType_Video) {
        return -1;
    }
    let Ok(sub) = t.GetGUID(&MF_MT_SUBTYPE) else {
        return -1;
    };
    let Ok(size) = t.GetUINT64(&MF_MT_FRAME_SIZE) else {
        return -1;
    };
    let Ok(rate) = t.GetUINT64(&MF_MT_FRAME_RATE) else {
        return -1;
    };
    let (width, height) = ((size >> 32) as usize, size as u32 as usize);
    let (num, den) = ((rate >> 32) as u32, rate as u32);
    if den == 0 {
        return -1;
    }
    media_foundation_modes()
        .position(|m| {
            subtype(m.pixel) == Some(sub)
                && m.width == width
                && m.height == height
                && u64::from(num) == u64::from(m.fps) * u64::from(den)
        })
        .map_or(-1, |index| index as i32)
}
