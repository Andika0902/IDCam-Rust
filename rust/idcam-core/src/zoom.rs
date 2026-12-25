//! Native camera zoom steps and digital zoom limits.
pub const MIN: f64 = 1.0;
pub const NATIVE_STEP: f64 = 1.0 + 1.0 / 16.0;
pub const DIGITAL_MAX: f64 = 4.0;

pub fn max_native_index(camera_max_ratio: f64) -> i32 {
    if !camera_max_ratio.is_finite() || camera_max_ratio <= MIN {
        return 0;
    }
    (camera_max_ratio.ln() / NATIVE_STEP.ln() + 1e-9).floor() as i32
}

pub fn native_ratio(index: i32) -> f64 {
    NATIVE_STEP.powi(index.max(0))
}

pub fn native_index(ratio: f64, max_index: i32) -> i32 {
    if ratio.is_nan() || ratio <= MIN {
        return 0;
    }
    let index = (ratio.ln() / NATIVE_STEP.ln()).round_ties_even() as i32;
    index.clamp(0, max_index.max(0))
}

pub fn native_max_reachable(camera_max_ratio: f64) -> f64 {
    native_ratio(max_native_index(camera_max_ratio))
}

pub fn clamp_digital(ratio: f64) -> f64 {
    if ratio.is_nan() {
        MIN
    } else {
        ratio.clamp(MIN, DIGITAL_MAX)
    }
}
