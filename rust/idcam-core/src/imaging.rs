//! BGRA frame processing. Scratch buffers are reused between calls.
use crate::settings::FilterSettings;
use std::fmt;

const ZOOM_EPSILON: f64 = 1e-9;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ProcessError {
    InvalidDimensions,
    BufferTooSmall,
    InvalidSettings,
    InvalidZoom,
}

impl fmt::Display for ProcessError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{self:?}")
    }
}
impl std::error::Error for ProcessError {}

pub fn bgra_len(width: usize, height: usize) -> Result<usize, ProcessError> {
    if width == 0 || height == 0 {
        return Err(ProcessError::InvalidDimensions);
    }
    width
        .checked_mul(height)
        .and_then(|n| n.checked_mul(4))
        .ok_or(ProcessError::InvalidDimensions)
}

pub struct FrameProcessor {
    scratch_a: Vec<u8>,
    scratch_b: Vec<u8>,
    x_axis: Vec<(usize, i32)>,
    y_axis: Vec<(usize, i32)>,
    lut: [[u8; 256]; 3],
    lut_for: Option<FilterSettings>,
}

impl Default for FrameProcessor {
    fn default() -> Self {
        Self {
            scratch_a: Vec::new(),
            scratch_b: Vec::new(),
            x_axis: Vec::new(),
            y_axis: Vec::new(),
            lut: [[0; 256]; 3],
            lut_for: None,
        }
    }
}

impl FrameProcessor {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn is_identity(filters: FilterSettings, zoom: f64) -> bool {
        filters.is_default() && zoom <= 1.0 + ZOOM_EPSILON
    }

    /// Process tightly packed BGRA. The caller owns both buffers.
    pub fn process(
        &mut self,
        src: &[u8],
        width: usize,
        height: usize,
        filters: FilterSettings,
        zoom: f64,
        dst: &mut [u8],
    ) -> Result<(), ProcessError> {
        let len = bgra_len(width, height)?;
        if src.len() < len || dst.len() < len {
            return Err(ProcessError::BufferTooSmall);
        }
        if !filters.is_valid() {
            return Err(ProcessError::InvalidSettings);
        }
        if !zoom.is_finite() || zoom < 1.0 {
            return Err(ProcessError::InvalidZoom);
        }
        let src = &src[..len];
        let dst = &mut dst[..len];
        let z = zoom > 1.0 + ZOOM_EPSILON;
        let c = filters.has_color_adjustment();
        let s = filters.sharpness > 0;
        if c {
            self.build_lut(filters);
        }
        if z {
            self.x_axis.resize(width, (0, 0));
            self.y_axis.resize(height, (0, 0));
        }
        if z && (c || s) {
            self.scratch_a.resize(len, 0);
        }
        if c && z && s {
            self.scratch_b.resize(len, 0);
        }
        if c && !z && s {
            self.scratch_a.resize(len, 0);
        }
        match (z, c, s) {
            (false, false, false) => dst.copy_from_slice(src),
            (true, false, false) => zoom_crop(
                src,
                dst,
                width,
                height,
                zoom,
                &mut self.x_axis,
                &mut self.y_axis,
            ),
            (false, true, false) => apply_color(src, dst, filters, &self.lut),
            (false, false, true) => sharpen(src, dst, width, height, filters.sharpness),
            (true, true, false) => {
                zoom_crop(
                    src,
                    &mut self.scratch_a,
                    width,
                    height,
                    zoom,
                    &mut self.x_axis,
                    &mut self.y_axis,
                );
                apply_color(&self.scratch_a, dst, filters, &self.lut);
            }
            (true, false, true) => {
                zoom_crop(
                    src,
                    &mut self.scratch_a,
                    width,
                    height,
                    zoom,
                    &mut self.x_axis,
                    &mut self.y_axis,
                );
                sharpen(&self.scratch_a, dst, width, height, filters.sharpness);
            }
            (false, true, true) => {
                apply_color(src, &mut self.scratch_a, filters, &self.lut);
                sharpen(&self.scratch_a, dst, width, height, filters.sharpness);
            }
            (true, true, true) => {
                zoom_crop(
                    src,
                    &mut self.scratch_a,
                    width,
                    height,
                    zoom,
                    &mut self.x_axis,
                    &mut self.y_axis,
                );
                apply_color(&self.scratch_a, &mut self.scratch_b, filters, &self.lut);
                sharpen(&self.scratch_b, dst, width, height, filters.sharpness);
            }
        }
        Ok(())
    }

    fn build_lut(&mut self, f: FilterSettings) {
        if self.lut_for == Some(f) {
            return;
        }
        let k = f.temperature as f64 / 100.0;
        for (channel, gain) in [1.0 - 0.25 * k, 1.0, 1.0 + 0.25 * k]
            .into_iter()
            .enumerate()
        {
            for v in 0..256 {
                let x = v as f64 / 255.0 * gain + f.brightness as f64 / 200.0;
                let x = ((x - 0.5) * (f.contrast as f64 / 100.0) + 0.5).clamp(0.0, 1.0);
                self.lut[channel][v] = (x.powf(1.0 / f.gamma) * 255.0).round_ties_even() as u8;
            }
        }
        self.lut_for = Some(f);
    }
}

fn axis(size: usize, zoom: f64, out: &mut [(usize, i32)]) {
    let span = size as f64 / zoom;
    let start = (size as f64 - span) / 2.0;
    for (i, item) in out.iter_mut().enumerate() {
        let s = (start + (i as f64 + 0.5) * span / size as f64 - 0.5).clamp(0.0, (size - 1) as f64);
        let floor = s.floor();
        *item = (
            floor as usize,
            ((s - floor) * 256.0).round_ties_even() as i32,
        );
    }
}

fn zoom_crop(
    src: &[u8],
    dst: &mut [u8],
    w: usize,
    h: usize,
    zoom: f64,
    xs: &mut [(usize, i32)],
    ys: &mut [(usize, i32)],
) {
    axis(w, zoom, xs);
    axis(h, zoom, ys);
    for (y, &(y0, fy)) in ys.iter().enumerate() {
        let y1 = (y0 + 1).min(h - 1);
        for (x, &(x0, fx)) in xs.iter().enumerate() {
            let x1 = (x0 + 1).min(w - 1);
            for ch in 0..4 {
                let p = |yy, xx| src[(yy * w + xx) * 4 + ch] as i32;
                let top = p(y0, x0) * (256 - fx) + p(y0, x1) * fx;
                let bottom = p(y1, x0) * (256 - fx) + p(y1, x1) * fx;
                dst[(y * w + x) * 4 + ch] = ((top * (256 - fy) + bottom * fy + 32768) >> 16) as u8;
            }
        }
    }
}

fn apply_color(src: &[u8], dst: &mut [u8], f: FilterSettings, lut: &[[u8; 256]; 3]) {
    let sat = (f.saturation as f64 * 256.0 / 100.0).round_ties_even() as i32;
    for (input, output) in src
        .as_chunks::<4>()
        .0
        .iter()
        .zip(dst.as_chunks_mut::<4>().0.iter_mut())
    {
        let mut b = lut[0][input[0] as usize] as i32;
        let mut g = lut[1][input[1] as usize] as i32;
        let mut r = lut[2][input[2] as usize] as i32;
        if f.saturation != 100 {
            let luma = (r * 77 + g * 150 + b * 29) >> 8;
            let adjust = |v: i32| (luma + (((v - luma) * sat) >> 8)).clamp(0, 255);
            b = adjust(b);
            g = adjust(g);
            r = adjust(r);
        }
        output.copy_from_slice(&[b as u8, g as u8, r as u8, input[3]]);
    }
}

fn sharpen(src: &[u8], dst: &mut [u8], w: usize, h: usize, sharpness: i32) {
    let amount = (sharpness as f64 / 100.0 * 1.5 * 256.0).round_ties_even() as i32;
    for y in 0..h {
        for x in 0..w {
            let i = (y * w + x) * 4;
            for ch in 0..3 {
                let center = src[i + ch] as i32;
                let mut sum = 0;
                for yy in [y.saturating_sub(1), y, (y + 1).min(h - 1)] {
                    for xx in [x.saturating_sub(1), x, (x + 1).min(w - 1)] {
                        sum += src[(yy * w + xx) * 4 + ch] as i32;
                    }
                }
                dst[i + ch] = (center + (9 * center - sum) * amount / 2304).clamp(0, 255) as u8;
            }
            dst[i + 3] = src[i + 3];
        }
    }
}
