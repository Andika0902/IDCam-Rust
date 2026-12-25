//! BGRA composition for a fixed-size virtual camera canvas.
use crate::imaging::{bgra_len, ProcessError};

/// Return an even, centered rectangle preserving the source aspect ratio.
pub fn fit_rect(
    sw: usize,
    sh: usize,
    dw: usize,
    dh: usize,
) -> Option<(usize, usize, usize, usize)> {
    if sw == 0 || sh == 0 || dw < 2 || dh < 2 {
        return None;
    }
    let (w, h) = if sw as u128 * dh as u128 >= sh as u128 * dw as u128 {
        (dw, (dw as u128 * sh as u128 / sw as u128) as usize)
    } else {
        ((dh as u128 * sw as u128 / sh as u128) as usize, dh)
    };
    let w = (w & !1).max(2).min(dw & !1);
    let h = (h & !1).max(2).min(dh & !1);
    Some((((dw - w) / 2) & !1, ((dh - h) / 2) & !1, w, h))
}

pub struct FrameComposer {
    width: usize,
    height: usize,
    crop: bool,
    canvas: Vec<u8>,
    transformed: Vec<u8>,
    columns: Vec<(usize, usize, i32)>,
    rows: Vec<(usize, usize, i32)>,
    map_size: (usize, usize, usize, usize),
}

impl FrameComposer {
    pub fn new(width: usize, height: usize, crop: bool) -> Result<Self, ProcessError> {
        if !(2..=3840).contains(&width) || !(2..=2160).contains(&height) {
            return Err(ProcessError::InvalidDimensions);
        }
        let (width, height) = (width & !1, height & !1);
        Ok(Self {
            width,
            height,
            crop,
            canvas: vec![0; bgra_len(width, height)?],
            transformed: Vec::new(),
            columns: Vec::new(),
            rows: Vec::new(),
            map_size: (0, 0, 0, 0),
        })
    }

    /// Mirror first, then rotate clockwise by 0, 90, 180 or 270 degrees.
    pub fn compose(
        &mut self,
        source: &[u8],
        sw: usize,
        sh: usize,
        rotation: u16,
        mirror: bool,
    ) -> Result<&[u8], ProcessError> {
        if sw < 2 || sh < 2 || source.len() != bgra_len(sw, sh)? {
            return Err(ProcessError::InvalidDimensions);
        }
        if !matches!(rotation, 0 | 90 | 180 | 270) {
            return Err(ProcessError::InvalidSettings);
        }
        let (iw, ih) = if rotation == 90 || rotation == 270 {
            (sh, sw)
        } else {
            (sw, sh)
        };
        let image = if rotation == 0 && !mirror {
            source
        } else {
            self.transformed.resize(source.len(), 0);
            for y in 0..ih {
                for x in 0..iw {
                    let (mx, sy) = match rotation {
                        90 => (y, sh - 1 - x),
                        180 => (sw - 1 - x, sh - 1 - y),
                        270 => (sw - 1 - y, x),
                        _ => (x, y),
                    };
                    let sx = if mirror { sw - 1 - mx } else { mx };
                    let from = (sy * sw + sx) * 4;
                    let to = (y * iw + x) * 4;
                    self.transformed[to..to + 4].copy_from_slice(&source[from..from + 4]);
                }
            }
            &self.transformed
        };
        if (iw, ih) == (self.width, self.height) {
            self.canvas.copy_from_slice(image);
            return Ok(&self.canvas);
        }
        let (cx, cy, sw, sh, x0, y0, rw, rh) = if self.crop {
            let (mut sw, mut sh) = (iw, ih);
            if iw as u128 * self.height as u128 > ih as u128 * self.width as u128 {
                sw = ((ih as u128 * self.width as u128 / self.height as u128) as usize).max(1);
            } else {
                sh = ((iw as u128 * self.height as u128 / self.width as u128) as usize).max(1);
            }
            (
                (iw - sw) / 2,
                (ih - sh) / 2,
                sw,
                sh,
                0,
                0,
                self.width,
                self.height,
            )
        } else {
            for pixel in self.canvas.as_chunks_mut::<4>().0 {
                *pixel = [0, 0, 0, 255];
            }
            let (x, y, w, h) = fit_rect(iw, ih, self.width, self.height).unwrap();
            (0, 0, iw, ih, x, y, w, h)
        };
        if sw == rw && sh == rh {
            for y in 0..rh {
                let from = ((y + cy) * iw + cx) * 4;
                let to = ((y + y0) * self.width + x0) * 4;
                self.canvas[to..to + rw * 4].copy_from_slice(&image[from..from + rw * 4]);
            }
            return Ok(&self.canvas);
        }
        if self.map_size != (sw, sh, rw, rh) {
            self.columns = scale_axis(sw, rw);
            self.rows = scale_axis(sh, rh);
            self.map_size = (sw, sh, rw, rh);
        }
        for (y, &(top, bottom, wy)) in self.rows.iter().enumerate() {
            for (x, &(left, right, wx)) in self.columns.iter().enumerate() {
                let out = ((y + y0) * self.width + x + x0) * 4;
                for c in 0..3 {
                    let at = |yy, xx| image[((yy + cy) * iw + xx + cx) * 4 + c] as i32;
                    let a = at(top, left) * (256 - wx) + at(top, right) * wx;
                    let b = at(bottom, left) * (256 - wx) + at(bottom, right) * wx;
                    self.canvas[out + c] = ((a * (256 - wy) + b * wy + 32768) >> 16) as u8;
                }
                self.canvas[out + 3] = 255;
            }
        }
        Ok(&self.canvas)
    }
}

fn scale_axis(source: usize, dest: usize) -> Vec<(usize, usize, i32)> {
    (0..dest)
        .map(|i| {
            let pos = (((2 * i as i128 + 1) * source as i128 * 65536 / (2 * dest as i128)) - 32768)
                .clamp(0, (source as i128 - 1) * 65536);
            let left = (pos >> 16) as usize;
            (left, (left + 1).min(source - 1), ((pos >> 8) & 255) as i32)
        })
        .collect()
}
