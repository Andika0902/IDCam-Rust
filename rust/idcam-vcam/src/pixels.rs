//! Pixel formats used by the Windows camera backends.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PixelFormat {
    Nv12,
    Yuy2,
    Rgb32,
    Rgb24BottomUp,
}

pub fn frame_bytes(format: PixelFormat, width: usize, height: usize) -> Option<usize> {
    if width == 0 || height == 0 {
        return None;
    }
    let pixels = width.checked_mul(height)?;
    match format {
        PixelFormat::Nv12 if width.is_multiple_of(2) && height.is_multiple_of(2) => {
            pixels.checked_mul(3).map(|n| n / 2)
        }
        PixelFormat::Yuy2 if width.is_multiple_of(2) => pixels.checked_mul(2),
        PixelFormat::Rgb32 => pixels.checked_mul(4),
        PixelFormat::Rgb24BottomUp => width
            .checked_mul(3)?
            .checked_add(3)
            .map(|n| n & !3)?
            .checked_mul(height),
        _ => None,
    }
}

fn y(b: u8, g: u8, r: u8) -> i32 {
    ((66 * r as i32 + 129 * g as i32 + 25 * b as i32 + 128) >> 8) + 16
}
fn cb(b: u8, g: u8, r: u8) -> i32 {
    ((-38 * r as i32 - 74 * g as i32 + 112 * b as i32 + 128) >> 8) + 128
}
fn cr(b: u8, g: u8, r: u8) -> i32 {
    ((112 * r as i32 - 94 * g as i32 - 18 * b as i32 + 128) >> 8) + 128
}
fn clamp(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

/// Convert tightly packed top-down BGRA into a caller-owned output buffer.
pub fn convert(
    format: PixelFormat,
    src: &[u8],
    width: usize,
    height: usize,
    dst: &mut [u8],
) -> Option<()> {
    let source_len = width.checked_mul(height)?.checked_mul(4)?;
    let output_len = frame_bytes(format, width, height)?;
    if src.len() != source_len || dst.len() < output_len {
        return None;
    }
    let dst = &mut dst[..output_len];
    match format {
        PixelFormat::Rgb32 => dst.copy_from_slice(src),
        PixelFormat::Rgb24BottomUp => {
            let stride = (width * 3 + 3) & !3;
            for row in 0..height {
                let out = &mut dst[(height - 1 - row) * stride..(height - row) * stride];
                out.fill(0);
                for x in 0..width {
                    out[x * 3..x * 3 + 3]
                        .copy_from_slice(&src[(row * width + x) * 4..(row * width + x) * 4 + 3]);
                }
            }
        }
        PixelFormat::Yuy2 => {
            for (s, d) in src
                .as_chunks::<8>()
                .0
                .iter()
                .zip(dst.as_chunks_mut::<4>().0.iter_mut())
            {
                let (b, g, r) = (s[0], s[1], s[2]);
                let (b1, g1, r1) = (s[4], s[5], s[6]);
                d.copy_from_slice(&[
                    clamp(y(b, g, r)),
                    clamp((cb(b, g, r) + cb(b1, g1, r1) + 1) >> 1),
                    clamp(y(b1, g1, r1)),
                    clamp((cr(b, g, r) + cr(b1, g1, r1) + 1) >> 1),
                ]);
            }
        }
        PixelFormat::Nv12 => {
            let uv = width * height;
            for row in (0..height).step_by(2) {
                for col in (0..width).step_by(2) {
                    let (mut u, mut v) = (0, 0);
                    for dy in 0..2 {
                        for dx in 0..2 {
                            let p = ((row + dy) * width + col + dx) * 4;
                            let (b, g, r) = (src[p], src[p + 1], src[p + 2]);
                            dst[(row + dy) * width + col + dx] = clamp(y(b, g, r));
                            u += cb(b, g, r);
                            v += cr(b, g, r);
                        }
                    }
                    let p = uv + row / 2 * width + col;
                    dst[p] = clamp((u + 2) >> 2);
                    dst[p + 1] = clamp((v + 2) >> 2);
                }
            }
        }
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn formats_preserve_black_and_layout() {
        let black = [0, 0, 0, 255].repeat(4);
        let mut nv12 = [0; 6];
        convert(PixelFormat::Nv12, &black, 2, 2, &mut nv12).unwrap();
        assert_eq!(nv12, [16, 16, 16, 16, 128, 128]);
        let mut yuy2 = [0; 8];
        convert(PixelFormat::Yuy2, &black, 2, 2, &mut yuy2).unwrap();
        assert_eq!(yuy2, [16, 128, 16, 128, 16, 128, 16, 128]);
        assert_eq!(frame_bytes(PixelFormat::Nv12, 3, 2), None);
    }
    #[test]
    fn rgb24_is_bottom_up_and_padded() {
        let src = [1, 2, 3, 255, 4, 5, 6, 255];
        let mut out = [9; 8];
        convert(PixelFormat::Rgb24BottomUp, &src, 1, 2, &mut out).unwrap();
        assert_eq!(out, [4, 5, 6, 0, 1, 2, 3, 0]);
    }
}
