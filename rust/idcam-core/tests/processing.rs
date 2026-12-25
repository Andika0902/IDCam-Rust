use idcam_core::imaging::{bgra_len, FrameProcessor, ProcessError};
use idcam_core::settings::FilterSettings;
use idcam_core::zoom;

fn solid(pixel: [u8; 4], w: usize, h: usize) -> Vec<u8> {
    pixel.repeat(w * h)
}

fn run(src: &[u8], w: usize, h: usize, f: FilterSettings, zoom: f64) -> Vec<u8> {
    let mut dst = vec![0; w * h * 4];
    FrameProcessor::new()
        .process(src, w, h, f, zoom, &mut dst)
        .unwrap();
    dst
}

#[test]
fn default_and_clamping() {
    let f = FilterSettings::default();
    assert!(f.is_default() && f.is_valid() && !f.has_color_adjustment());
    let bad = FilterSettings {
        brightness: 900,
        contrast: -5,
        saturation: 999,
        temperature: -999,
        sharpness: 500,
        gamma: f64::NAN,
    };
    assert!(!bad.is_valid());
    assert_eq!(
        bad.clamped(),
        FilterSettings {
            brightness: 100,
            contrast: 0,
            saturation: 200,
            temperature: -100,
            sharpness: 100,
            gamma: 1.0
        }
    );
    assert!(!FilterSettings { sharpness: 50, ..f }.has_color_adjustment());
}

#[test]
fn zoom_steps_and_limits() {
    assert_eq!(zoom::max_native_index(f64::NAN), 0);
    assert_eq!(zoom::max_native_index(1.0), 0);
    for i in 0..30 {
        let ratio = zoom::native_ratio(i);
        assert_eq!(zoom::max_native_index(ratio), i);
        assert_eq!(zoom::native_index(ratio, 40), i);
    }
    assert_eq!(zoom::native_index(4.0, 3), 3);
    assert_eq!(zoom::clamp_digital(f64::NAN), 1.0);
    assert_eq!(zoom::clamp_digital(9.0), 4.0);
}

#[test]
fn validates_dimensions_buffers_and_settings() {
    let mut p = FrameProcessor::new();
    let f = FilterSettings::default();
    assert_eq!(bgra_len(0, 1), Err(ProcessError::InvalidDimensions));
    assert_eq!(
        bgra_len(usize::MAX, 2),
        Err(ProcessError::InvalidDimensions)
    );
    assert_eq!(
        p.process(&[0; 4], 2, 1, f, 1.0, &mut [0; 8]),
        Err(ProcessError::BufferTooSmall)
    );
    assert_eq!(
        p.process(&[0; 4], 1, 1, f, f64::NAN, &mut [0; 4]),
        Err(ProcessError::InvalidZoom)
    );
    assert_eq!(
        p.process(
            &[0; 4],
            1,
            1,
            FilterSettings { gamma: 0.0, ..f },
            1.0,
            &mut [0; 4]
        ),
        Err(ProcessError::InvalidSettings)
    );
}

#[test]
fn identity_and_source_preservation() {
    let src: Vec<u8> = (0..192).map(|n| n as u8).collect();
    let original = src.clone();
    assert!(FrameProcessor::is_identity(FilterSettings::default(), 1.0));
    assert_eq!(run(&src, 8, 6, FilterSettings::default(), 1.0), src);
    let f = FilterSettings {
        brightness: 20,
        contrast: 130,
        saturation: 150,
        temperature: 30,
        sharpness: 50,
        gamma: 1.2,
    };
    let dst = run(&src, 8, 6, f, 1.5);
    assert_ne!(dst, src);
    assert_eq!(src, original);
    for (a, b) in src
        .as_chunks::<4>()
        .0
        .iter()
        .zip(run(&src, 8, 6, f, 1.0).as_chunks::<4>().0.iter())
    {
        assert_eq!(a[3], b[3]);
    }
}

#[test]
fn color_adjustments_and_alpha() {
    let src = solid([40, 80, 200, 73], 4, 3);
    let f = FilterSettings::default();
    let gray = run(&src, 4, 3, FilterSettings { saturation: 0, ..f }, 1.0);
    assert_eq!(gray[0], gray[1]);
    assert_eq!(gray[1], gray[2]);
    assert_eq!(gray[3], 73);
    let warm = run(
        &solid([120, 120, 120, 255], 1, 1),
        1,
        1,
        FilterSettings {
            temperature: 100,
            ..f
        },
        1.0,
    );
    assert!(warm[0] < 120 && warm[2] > 120);
    assert_eq!(warm[1], 120);
    let bright = run(
        &src,
        4,
        3,
        FilterSettings {
            brightness: 40,
            ..f
        },
        1.0,
    );
    assert!(bright[0] > src[0]);
    let gamma = run(
        &solid([128, 128, 128, 255], 1, 1),
        1,
        1,
        FilterSettings { gamma: 2.0, ..f },
        1.0,
    );
    assert!(gamma[0] > 128);
}

#[test]
fn sharpen_handles_edges_and_single_pixel() {
    let f = FilterSettings {
        sharpness: 100,
        ..FilterSettings::default()
    };
    let flat = solid([90, 90, 90, 255], 4, 4);
    assert_eq!(run(&flat, 4, 4, f, 1.0), flat);
    assert_eq!(run(&[7, 8, 9, 10], 1, 1, f, 1.0), [7, 8, 9, 10]);
    let edge: Vec<u8> = (0..4)
        .flat_map(|x| {
            let v = if x < 2 { 80 } else { 160 };
            [v, v, v, 255]
        })
        .collect();
    let out = run(&edge, 4, 1, f, 1.0);
    assert!(out[4] < 80 && out[8] > 160);
}

#[test]
fn zoom_and_reuse_across_stage_combinations_and_sizes() {
    let mut p = FrameProcessor::new();
    for (w, h) in [(16, 12), (1, 1), (2, 3), (20, 10), (4, 4)] {
        let src: Vec<u8> = (0..w * h * 4).map(|n| (n % 256) as u8).collect();
        for z in [1.0, 2.0] {
            for color in [false, true] {
                for sharp in [false, true] {
                    let f = FilterSettings {
                        brightness: if color { 20 } else { 0 },
                        sharpness: if sharp { 50 } else { 0 },
                        ..FilterSettings::default()
                    };
                    let mut dst = vec![0; src.len()];
                    p.process(&src, w, h, f, z, &mut dst).unwrap();
                    assert_eq!(dst, run(&src, w, h, f, z));
                }
            }
        }
    }
    let src: Vec<u8> = (0..16).flat_map(|x| [x * 16, 0, 0, 255]).collect();
    let out = run(&src, 16, 1, FilterSettings::default(), 2.0);
    assert!(out[0] > src[0] && out[60] < src[60]);
}
