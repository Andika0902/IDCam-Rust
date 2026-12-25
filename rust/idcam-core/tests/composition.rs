use idcam_core::composition::{fit_rect, FrameComposer};

fn marked(w: usize, h: usize) -> Vec<u8> {
    (0..h)
        .flat_map(|y| (0..w).flat_map(move |x| [x as u8, y as u8, 7, 255]))
        .collect()
}

fn pixel(data: &[u8], width: usize, x: usize, y: usize) -> &[u8] {
    let i = (y * width + x) * 4;
    &data[i..i + 4]
}

#[test]
fn rotations_and_mirror_match_reference_coordinates() {
    let mut composer = FrameComposer::new(8, 6, false).unwrap();
    let image = marked(8, 6);
    assert_eq!(composer.compose(&image, 8, 6, 0, false).unwrap(), image);
    assert_eq!(
        pixel(composer.compose(&image, 8, 6, 0, true).unwrap(), 8, 0, 2),
        [7, 2, 7, 255]
    );
    assert_eq!(
        pixel(composer.compose(&image, 8, 6, 180, false).unwrap(), 8, 0, 0),
        [7, 5, 7, 255]
    );
    let portrait = marked(6, 8);
    let rotated = composer.compose(&portrait, 6, 8, 90, false).unwrap();
    assert_eq!(pixel(rotated, 8, 7, 0), [0, 0, 7, 255]);
    assert_eq!(pixel(rotated, 8, 0, 0), [0, 7, 7, 255]);
    let rotated = composer.compose(&portrait, 6, 8, 270, false).unwrap();
    assert_eq!(pixel(rotated, 8, 0, 5), [0, 0, 7, 255]);
    assert_eq!(pixel(rotated, 8, 0, 0), [5, 0, 7, 255]);
}

#[test]
fn crop_and_letterbox() {
    let mut crop = FrameComposer::new(24, 18, true).unwrap();
    let image = crop.compose(&marked(32, 18), 32, 18, 0, false).unwrap();
    assert_eq!(pixel(image, 24, 0, 0), [4, 0, 7, 255]);
    assert_eq!(pixel(image, 24, 23, 17), [27, 17, 7, 255]);
    let mut letterbox = FrameComposer::new(16, 8, false).unwrap();
    let image = letterbox.compose(&[255; 128], 4, 8, 0, false).unwrap();
    assert_eq!(pixel(image, 16, 0, 4), [0, 0, 0, 255]);
    assert_eq!(pixel(image, 16, 8, 4), [255; 4]);
    assert_eq!(fit_rect(640, 480, 1280, 720), Some((160, 0, 960, 720)));
}

#[test]
fn scaled_color_and_invalid_inputs() {
    let mut composer = FrameComposer::new(64, 36, false).unwrap();
    let image = [30, 200, 10, 255].repeat(32 * 18);
    assert!(composer
        .compose(&image, 32, 18, 0, false)
        .unwrap()
        .as_chunks::<4>()
        .0
        .iter()
        .all(|p| *p == [30, 200, 10, 255]));
    assert!(composer.compose(&image, 32, 18, 45, false).is_err());
    assert!(composer.compose(&image[..10], 32, 18, 0, false).is_err());
    assert!(FrameComposer::new(4000, 2000, false).is_err());
}
