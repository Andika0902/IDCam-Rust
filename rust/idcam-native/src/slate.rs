//! Windows GDI rendering for the virtual camera's waiting image.
use std::{ffi::c_void, mem::size_of, ptr};
use windows_sys::Win32::{Foundation::RECT, Graphics::Gdi::*};

unsafe fn centered(dc: HDC, text: &str, y: i32, width: i32, height: i32, color: u32, weight: u32) {
    let face: Vec<u16> = "Segoe UI".encode_utf16().chain(Some(0)).collect();
    let text: Vec<u16> = text.encode_utf16().chain(Some(0)).collect();
    let font = CreateFontW(
        -height,
        0,
        0,
        0,
        weight as i32,
        0,
        0,
        0,
        DEFAULT_CHARSET as u32,
        OUT_DEFAULT_PRECIS as u32,
        CLIP_DEFAULT_PRECIS as u32,
        CLEARTYPE_QUALITY as u32,
        (DEFAULT_PITCH | FF_DONTCARE) as u32,
        face.as_ptr(),
    );
    if font.is_null() {
        return;
    }
    let previous = SelectObject(dc, font);
    SetTextColor(dc, color);
    let mut rect = RECT {
        left: 0,
        top: y - height,
        right: width,
        bottom: y + height,
    };
    DrawTextW(
        dc,
        text.as_ptr(),
        -1,
        &mut rect,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
    );
    SelectObject(dc, previous);
    DeleteObject(font);
}

const fn rgb(r: u32, g: u32, b: u32) -> u32 {
    r | (g << 8) | (b << 16)
}

/// Render into a caller-owned, top-down BGRA buffer.
///
/// # Safety
/// The caller must supply a writable buffer of at least `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn idcam_build_slate(
    width: i32,
    height: i32,
    dst: *mut u8,
    len: usize,
) -> i32 {
    if width <= 0 || height <= 0 || dst.is_null() {
        return 0;
    }
    let Some(bytes) = (width as usize)
        .checked_mul(height as usize)
        .and_then(|n| n.checked_mul(4))
    else {
        return 0;
    };
    if bytes > len || bytes > isize::MAX as usize {
        return 0;
    }
    let output = std::slice::from_raw_parts_mut(dst, bytes);
    for pixel in output.as_chunks_mut::<4>().0 {
        pixel.copy_from_slice(&[0x31, 0x28, 0x22, 0]);
    }
    let dc = CreateCompatibleDC(ptr::null_mut());
    if dc.is_null() {
        return 1;
    }
    let mut info: BITMAPINFO = std::mem::zeroed();
    info.bmiHeader.biSize = size_of::<BITMAPINFOHEADER>() as u32;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    let mut bits: *mut c_void = ptr::null_mut();
    let bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &mut bits, ptr::null_mut(), 0);
    if bitmap.is_null() || bits.is_null() {
        if !bitmap.is_null() {
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
        return 1;
    }
    let previous = SelectObject(dc, bitmap);
    ptr::copy_nonoverlapping(output.as_ptr(), bits.cast::<u8>(), bytes);
    SetBkMode(dc, TRANSPARENT as i32);
    let title = height / 11;
    // Use i64 for intermediate coordinates.
    let center = (i64::from(height) * 45 / 100) as i32;
    centered(
        dc,
        "IDCam Virtual Camera",
        center,
        width,
        title,
        rgb(0xee, 0xee, 0xee),
        FW_SEMIBOLD,
    );
    let brush = CreateSolidBrush(rgb(0, 0xad, 0xb5));
    if !brush.is_null() {
        let bar_width = width / 8;
        let rect = RECT {
            left: (width - bar_width) / 2,
            top: center + title,
            right: width - (width - bar_width) / 2,
            bottom: center + title + (height / 180).max(2),
        };
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
    centered(
        dc,
        "Menunggu kamera dari IDCam. Nyalakan kamera di aplikasi IDCam.",
        center + title * 2,
        width,
        height / 24,
        rgb(0x9a, 0xa4, 0xb0),
        FW_NORMAL,
    );
    GdiFlush();
    ptr::copy_nonoverlapping(bits.cast::<u8>(), output.as_mut_ptr(), bytes);
    for pixel in output.as_chunks_mut::<4>().0 {
        pixel[3] = 255;
    }
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_buffer_and_renders_opaque_pixels() {
        let mut buffer = vec![0; 320 * 240 * 4];
        unsafe {
            assert_eq!(idcam_build_slate(320, 240, buffer.as_mut_ptr(), 1), 0);
            assert_eq!(
                idcam_build_slate(320, 240, buffer.as_mut_ptr(), buffer.len()),
                1
            );
        }
        assert!(buffer
            .as_chunks::<4>()
            .0
            .iter()
            .all(|pixel| pixel[3] == 255));
        assert_eq!(&buffer[..4], &[0x31, 0x28, 0x22, 255]);
    }
}
