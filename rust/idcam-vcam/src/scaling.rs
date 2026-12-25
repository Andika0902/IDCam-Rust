//! Letterbox BGRA into a canvas, matching the Windows camera scaler.
pub fn fit_rect(
    sw: usize,
    sh: usize,
    dw: usize,
    dh: usize,
) -> Option<(usize, usize, usize, usize)> {
    if sw == 0 || sh == 0 || dw == 0 || dh == 0 {
        return None;
    }
    let (w, h) = if sw as u128 * dh as u128 >= sh as u128 * dw as u128 {
        (dw, (dw as u128 * sh as u128 / sw as u128) as usize)
    } else {
        ((dh as u128 * sw as u128 / sh as u128) as usize, dh)
    };
    let mut w = (w & !1).max(2).min(dw & !1);
    let mut h = (h & !1).max(2).min(dh & !1);
    if w < 2 {
        w = dw;
    }
    if h < 2 {
        h = dh;
    }
    Some((((dw - w) / 2) & !1, ((dh - h) / 2) & !1, w, h))
}

fn axis(i: usize, source: usize, dest: usize) -> (usize, usize, i32) {
    let pos = (((2 * i as i128 + 1) * source as i128 * 65536 / (2 * dest as i128)) - 32768)
        .clamp(0, (source as i128 - 1) * 65536);
    let left = (pos >> 16) as usize;
    (left, (left + 1).min(source - 1), ((pos >> 8) & 255) as i32)
}

/// Scale into a tightly packed canvas. Scratch holds three integers per output column.
pub fn scale(
    src: &[u8],
    sw: usize,
    sh: usize,
    dst: &mut [u8],
    dw: usize,
    dh: usize,
    scratch: &mut [i32],
) -> Option<()> {
    let src_len = sw.checked_mul(sh)?.checked_mul(4)?;
    let dst_len = dw.checked_mul(dh)?.checked_mul(4)?;
    let (x0, y0, w, h) = fit_rect(sw, sh, dw, dh)?;
    if src.len() < src_len || dst.len() < dst_len || scratch.len() < w.checked_mul(3)? {
        return None;
    }
    if sw == dw && sh == dh {
        dst[..dst_len].copy_from_slice(&src[..src_len]);
        return Some(());
    }
    for p in dst[..dst_len].as_chunks_mut::<4>().0 {
        p.copy_from_slice(&[0, 0, 0, 255]);
    }
    for x in 0..w {
        let (left, right, weight) = axis(x, sw, w);
        scratch[x] = left as i32;
        scratch[w + x] = right as i32;
        scratch[2 * w + x] = weight;
    }
    for y in 0..h {
        let (top, bottom, wy) = axis(y, sh, h);
        for x in 0..w {
            let (left, right, wx) = (
                scratch[x] as usize,
                scratch[w + x] as usize,
                scratch[2 * w + x],
            );
            let out = ((y + y0) * dw + x + x0) * 4;
            for c in 0..3 {
                let upper = src[(top * sw + left) * 4 + c] as i32 * (256 - wx)
                    + src[(top * sw + right) * 4 + c] as i32 * wx;
                let lower = src[(bottom * sw + left) * 4 + c] as i32 * (256 - wx)
                    + src[(bottom * sw + right) * 4 + c] as i32 * wx;
                dst[out + c] = ((upper * (256 - wy) + lower * wy + 32768) >> 16) as u8;
            }
            dst[out + 3] = 255;
        }
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn letterboxes_and_preserves_identity() {
        assert_eq!(fit_rect(640, 480, 1920, 1080), Some((240, 0, 1440, 1080)));
        let src = [10, 20, 30, 42].repeat(4);
        let mut dst = [0; 16];
        scale(&src, 2, 2, &mut dst, 2, 2, &mut [0; 6]).unwrap();
        assert_eq!(dst.as_slice(), src);
        let mut wide = [0; 48];
        scale(&src, 2, 2, &mut wide, 6, 2, &mut [0; 18]).unwrap();
        assert_eq!(&wide[..4], &[0, 0, 0, 255]);
        assert_eq!(&wide[4..8], &[0, 0, 0, 255]);
        assert_eq!(&wide[8..12], &[10, 20, 30, 255]);
    }
}
