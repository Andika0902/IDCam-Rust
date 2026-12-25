//! C ABI for incremental integration with the existing Windows camera servers.
#[cfg(windows)]
mod dll;
#[cfg(windows)]
mod ds_enum;
#[cfg(windows)]
mod factory;
#[cfg(windows)]
mod mf_activate;
#[cfg(windows)]
mod mf_types;
#[cfg(windows)]
mod registration;
#[cfg(windows)]
mod slate;
use idcam_vcam::modes::{directshow_modes, find_directshow_mode, media_foundation_modes};
use idcam_vcam::pixels::{convert, frame_bytes, PixelFormat};
use idcam_vcam::queue::TokenQueue;
use idcam_vcam::reader::{FrameInfo, FrameReader, ReadResult};
use idcam_vcam::timing::FrameClock;
use std::ffi::c_void;

/// # Safety
/// The mapped region must remain readable until the returned reader is freed.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_attach(base: *const u8, size: usize) -> *mut c_void {
    FrameReader::attach(base, size).map_or(std::ptr::null_mut(), |reader| {
        Box::into_raw(Box::new(reader)).cast()
    })
}

/// # Safety
/// The handle must be live and exclusively owned by the caller.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_free(handle: *mut c_void) {
    if !handle.is_null() {
        drop(Box::from_raw(handle.cast::<FrameReader>()));
    }
}

/// # Safety
/// The handle must be live and used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_healthy(handle: *const c_void, now: u32) -> i32 {
    handle
        .cast::<FrameReader>()
        .as_ref()
        .map_or(0, |r| i32::from(r.healthy(now)))
}

/// # Safety
/// The handle must be live and used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_alive(handle: *const c_void, now: u32) -> i32 {
    handle
        .cast::<FrameReader>()
        .as_ref()
        .map_or(0, |r| i32::from(r.writer_alive(now)))
}

/// # Safety
/// The handle must be live and used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_counter(handle: *const c_void) -> u32 {
    handle
        .cast::<FrameReader>()
        .as_ref()
        .map_or(0, FrameReader::latest_counter)
}

/// # Safety
/// The handle must be live for this call.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_stale_threshold(handle: *const c_void) -> u32 {
    handle
        .cast::<FrameReader>()
        .as_ref()
        .map_or(250, FrameReader::current_stale_threshold)
}

#[no_mangle]
pub extern "C" fn idcam_reader_threshold(fps: u32) -> u32 {
    FrameReader::stale_threshold_ms(fps)
}

/// # Safety
/// The handle must be live and `age` must point to writable storage.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_age(handle: *const c_void, now: u32, age: *mut u32) -> i32 {
    let Some(age) = age.as_mut() else { return 0 };
    let Some(reader) = handle.cast::<FrameReader>().as_ref() else {
        return 0;
    };
    match reader.latest_age_ms(now) {
        Some(value) => {
            *age = value;
            1
        }
        None => 0,
    }
}

/// # Safety
/// The handle must be exclusive, info writable, and dst writable for len bytes.
#[no_mangle]
pub unsafe extern "C" fn idcam_reader_read(
    handle: *mut c_void,
    dst: *mut u8,
    len: usize,
    info: *mut FrameInfo,
) -> i32 {
    let (Some(reader), Some(info)) = (handle.cast::<FrameReader>().as_mut(), info.as_mut()) else {
        return 0;
    };
    let buffer = if len == 0 {
        &mut []
    } else if dst.is_null() || len > isize::MAX as usize {
        return 0;
    } else {
        std::slice::from_raw_parts_mut(dst, len)
    };
    match reader.read(buffer, info) {
        ReadResult::NoFrame => 0,
        ReadResult::Unchanged => 1,
        ReadResult::Updated => 2,
        ReadResult::Torn => 3,
        ReadResult::BufferTooSmall => 4,
    }
}

/// Scale BGRA with caller-owned scratch storage.
///
/// # Safety
/// All pointers must describe valid, non-overlapping buffers of the stated lengths.
#[no_mangle]
#[allow(clippy::too_many_arguments)] // Mirrors the C buffer ABI.
pub unsafe extern "C" fn idcam_scale_bgra(
    src: *const u8,
    src_len: usize,
    sw: usize,
    sh: usize,
    dst: *mut u8,
    dst_len: usize,
    dw: usize,
    dh: usize,
    scratch: *mut i32,
    scratch_len: usize,
) -> i32 {
    if src.is_null()
        || dst.is_null()
        || scratch.is_null()
        || [sw, sh, dw, dh].iter().any(|&n| n == 0 || n > 8192)
        || src_len != sw * sh * 4
        || dst_len != dw * dh * 4
        || scratch_len > isize::MAX as usize / std::mem::size_of::<i32>()
    {
        return 0;
    }
    let src = std::slice::from_raw_parts(src, src_len);
    let dst = std::slice::from_raw_parts_mut(dst, dst_len);
    let scratch = std::slice::from_raw_parts_mut(scratch, scratch_len);
    i32::from(idcam_vcam::scaling::scale(src, sw, sh, dst, dw, dh, scratch).is_some())
}

#[repr(C)]
pub struct NativeMode {
    pixel: u32,
    width: u32,
    height: u32,
    fps: u32,
}

fn pixel_id(pixel: PixelFormat) -> u32 {
    match pixel {
        PixelFormat::Nv12 => 0,
        PixelFormat::Yuy2 => 1,
        PixelFormat::Rgb32 => 2,
        PixelFormat::Rgb24BottomUp => 3,
    }
}

/// # Safety
/// `out` must point to writable storage for a NativeMode.
#[no_mangle]
pub unsafe extern "C" fn idcam_mf_mode_at(index: usize, out: *mut NativeMode) -> i32 {
    let Some(out) = out.as_mut() else { return 0 };
    let Some(mode) = media_foundation_modes().nth(index) else {
        return 0;
    };
    *out = NativeMode {
        pixel: pixel_id(mode.pixel),
        width: mode.width as u32,
        height: mode.height as u32,
        fps: mode.fps,
    };
    1
}

/// # Safety
/// `out` must point to writable storage for a NativeMode.
#[no_mangle]
pub unsafe extern "C" fn idcam_ds_mode_at(index: usize, out: *mut NativeMode) -> i32 {
    let Some(out) = out.as_mut() else { return 0 };
    let Some(mode) = directshow_modes().nth(index) else {
        return 0;
    };
    *out = NativeMode {
        pixel: pixel_id(mode.pixel),
        width: mode.width as u32,
        height: mode.height as u32,
        fps: mode.fps,
    };
    1
}

#[no_mangle]
pub extern "C" fn idcam_ds_find_mode(pixel: u32, width: u32, height: u32, interval: i64) -> i32 {
    let pixel = match pixel {
        1 => PixelFormat::Yuy2,
        3 => PixelFormat::Rgb24BottomUp,
        _ => return -1,
    };
    find_directshow_mode(pixel, width as usize, height as usize, interval)
        .map_or(-1, |index| index as i32)
}

#[no_mangle]
pub extern "C" fn idcam_mf_find_mode(
    pixel: u32,
    width: u32,
    height: u32,
    numerator: u32,
    denominator: u32,
) -> i32 {
    if denominator == 0 {
        return -1;
    }
    media_foundation_modes()
        .position(|m| {
            pixel_id(m.pixel) == pixel
                && m.width == width as usize
                && m.height == height as usize
                && numerator as u64 == m.fps as u64 * denominator as u64
        })
        .map_or(-1, |index| index as i32)
}

/// The caller retains ownership of each token. The queue stores opaque values only.
#[no_mangle]
pub extern "C" fn idcam_queue_create(capacity: usize) -> *mut c_void {
    Box::into_raw(Box::new(TokenQueue::<usize>::new(capacity.clamp(1, 4096)))).cast()
}

/// # Safety
/// `queue` must be a live queue from `idcam_queue_create`, used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_push(queue: *mut c_void, token: usize) -> i32 {
    let Some(queue) = queue.cast::<TokenQueue<usize>>().as_mut() else {
        return 0;
    };
    i32::from(queue.push(token).is_ok())
}

/// # Safety
/// `queue` must be live and exclusive, and `token` must point to writable storage.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_pop(queue: *mut c_void, token: *mut usize) -> i32 {
    if token.is_null() {
        return 0;
    }
    let Some(queue) = queue.cast::<TokenQueue<usize>>().as_mut() else {
        return 0;
    };
    let Some(value) = queue.pop() else { return 0 };
    token.write(value);
    1
}

/// # Safety
/// `queue` must point to a live queue, with no concurrent modifications.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_len(queue: *const c_void) -> usize {
    queue
        .cast::<TokenQueue<usize>>()
        .as_ref()
        .map_or(0, TokenQueue::len)
}

/// # Safety
/// `queue` must point to a live queue, with no concurrent modifications.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_capacity(queue: *const c_void) -> usize {
    queue
        .cast::<TokenQueue<usize>>()
        .as_ref()
        .map_or(0, TokenQueue::capacity)
}

/// # Safety
/// `queue` must point to a live queue, with no concurrent modifications.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_overflow(queue: *const c_void) -> u64 {
    queue
        .cast::<TokenQueue<usize>>()
        .as_ref()
        .map_or(0, TokenQueue::overflow)
}

/// # Safety
/// `queue` must point to a live queue, with no concurrent modifications.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_high_water(queue: *const c_void) -> usize {
    queue
        .cast::<TokenQueue<usize>>()
        .as_ref()
        .map_or(0, TokenQueue::high_water)
}

/// # Safety
/// `queue` must be null or a live queue from `idcam_queue_create`, freed once.
/// The caller must release any owned tokens before destroying the queue.
#[no_mangle]
pub unsafe extern "C" fn idcam_queue_destroy(queue: *mut c_void) {
    if !queue.is_null() {
        drop(Box::from_raw(queue.cast::<TokenQueue<usize>>()));
    }
}

/// Opaque Media Foundation clock. The caller owns the returned allocation.
#[no_mangle]
pub extern "C" fn idcam_clock_create() -> *mut FrameClock {
    Box::into_raw(Box::new(FrameClock::default()))
}

/// # Safety
/// `clock` must be a live pointer returned by `idcam_clock_create`, used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_reset(clock: *mut FrameClock, now: i64, fps: u32) {
    if let Some(clock) = clock.as_mut() {
        clock.reset(now, fps);
    }
}

/// # Safety
/// `clock` must point to a live clock and must not be concurrently modified.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_due(clock: *const FrameClock) -> i64 {
    clock.as_ref().map_or(0, FrameClock::due)
}

/// # Safety
/// `clock` must point to a live clock and must not be concurrently modified.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_wait(clock: *const FrameClock, now: i64) -> i64 {
    clock.as_ref().map_or(0, |clock| clock.wait(now))
}

/// # Safety
/// `clock` must point to a live clock and must not be concurrently modified.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_index(clock: *const FrameClock) -> u64 {
    clock.as_ref().map_or(0, FrameClock::index)
}

/// # Safety
/// `clock` must point to a live clock and must not be concurrently modified.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_fps(clock: *const FrameClock) -> u32 {
    clock.as_ref().map_or(0, FrameClock::fps)
}

#[repr(C)]
pub struct ClockTick {
    time: i64,
    duration: i64,
    dropped: u32,
}

/// # Safety
/// `clock` must point to a live clock, used exclusively.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_take(clock: *mut FrameClock, now: i64) -> ClockTick {
    let Some(clock) = clock.as_mut() else {
        return ClockTick {
            time: 0,
            duration: 0,
            dropped: 0,
        };
    };
    let tick = clock.take(now);
    ClockTick {
        time: tick.time,
        duration: tick.duration,
        dropped: tick.dropped,
    }
}

/// # Safety
/// `clock` must be null or a pointer returned by `idcam_clock_create` and freed once.
#[no_mangle]
pub unsafe extern "C" fn idcam_clock_destroy(clock: *mut FrameClock) {
    if !clock.is_null() {
        drop(Box::from_raw(clock));
    }
}

/// Convert top-down BGRA to a camera output format.
///
/// # Safety
/// The caller must provide valid, non-overlapping input and output buffers of
/// the supplied lengths for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn idcam_convert_bgra(
    format: u32,
    src: *const u8,
    src_len: usize,
    width: usize,
    height: usize,
    dst: *mut u8,
    dst_len: usize,
) -> i32 {
    let format = match format {
        0 => PixelFormat::Nv12,
        1 => PixelFormat::Yuy2,
        2 => PixelFormat::Rgb32,
        3 => PixelFormat::Rgb24BottomUp,
        _ => return 0,
    };
    let Some(required) = width.checked_mul(height).and_then(|n| n.checked_mul(4)) else {
        return 0;
    };
    let Some(output) = frame_bytes(format, width, height) else {
        return 0;
    };
    if src.is_null()
        || dst.is_null()
        || src_len != required
        || dst_len < output
        || required > isize::MAX as usize
        || output > isize::MAX as usize
    {
        return 0;
    }
    let input = std::slice::from_raw_parts(src, required);
    let target = std::slice::from_raw_parts_mut(dst, output);
    i32::from(convert(format, input, width, height, target).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn clock_ffi_matches_rust_timing() {
        unsafe {
            let clock = idcam_clock_create();
            idcam_clock_reset(clock, 100, 60);
            assert_eq!(idcam_clock_due(clock), 100);
            assert_eq!(idcam_clock_wait(clock, 50), 50);
            let tick = idcam_clock_take(clock, 100);
            assert_eq!((tick.time, tick.duration, tick.dropped), (100, 166_666, 0));
            let late = idcam_clock_take(clock, 10_000_100);
            assert_eq!(late.dropped, 59);
            idcam_clock_destroy(clock);
        }
    }
    #[test]
    fn converts_and_rejects_invalid_lengths() {
        let src = [0, 0, 0, 255].repeat(4);
        let mut dst = [0; 6];
        assert_eq!(
            unsafe {
                idcam_convert_bgra(
                    0,
                    src.as_ptr(),
                    src.len(),
                    2,
                    2,
                    dst.as_mut_ptr(),
                    dst.len(),
                )
            },
            1
        );
        assert_eq!(dst, [16, 16, 16, 16, 128, 128]);
        assert_eq!(
            unsafe { idcam_convert_bgra(0, src.as_ptr(), 1, 2, 2, dst.as_mut_ptr(), dst.len()) },
            0
        );
    }
}
