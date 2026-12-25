use idcam_core::imaging::{bgra_len, FrameProcessor};
use idcam_core::settings::FilterSettings;
use std::hint::black_box;
use std::time::Instant;

fn main() {
    let (w, h) = (1920, 1080);
    let len = bgra_len(w, h).unwrap();
    let src: Vec<u8> = (0..len).map(|i| (i % 256) as u8).collect();
    let mut dst = vec![0; len];
    let mut processor = FrameProcessor::new();
    for (name, filters, zoom) in [
        ("identity", FilterSettings::default(), 1.0),
        (
            "color",
            FilterSettings {
                brightness: 20,
                saturation: 120,
                ..Default::default()
            },
            1.0,
        ),
        (
            "zoom_color_sharp",
            FilterSettings {
                brightness: 20,
                sharpness: 50,
                ..Default::default()
            },
            1.5,
        ),
    ] {
        processor
            .process(&src, w, h, filters, zoom, &mut dst)
            .unwrap();
        let start = Instant::now();
        let mut times = Vec::new();
        for _ in 0..20 {
            let frame = Instant::now();
            processor
                .process(black_box(&src), w, h, filters, zoom, black_box(&mut dst))
                .unwrap();
            times.push(frame.elapsed().as_secs_f64() * 1000.0);
        }
        let total = start.elapsed().as_secs_f64();
        times.sort_by(f64::total_cmp);
        println!(
            "{name}: frames=20 fps={:.1} p50_ms={:.2} p95_ms={:.2}",
            20.0 / total,
            times[9],
            times[18]
        );
    }
}
