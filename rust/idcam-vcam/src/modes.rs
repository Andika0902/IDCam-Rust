use crate::pixels::PixelFormat;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Mode {
    pub pixel: PixelFormat,
    pub width: usize,
    pub height: usize,
    pub fps: u32,
}

/// DirectShow advertises YUY2 followed by bottom-up RGB24.
pub fn directshow_modes() -> impl Iterator<Item = Mode> {
    [PixelFormat::Yuy2, PixelFormat::Rgb24BottomUp]
        .into_iter()
        .flat_map(|pixel| {
            media_foundation_modes()
                .take(24)
                .map(move |m| Mode { pixel, ..m })
        })
}

pub fn find_directshow_mode(
    pixel: PixelFormat,
    width: usize,
    height: usize,
    interval: i64,
) -> Option<usize> {
    directshow_modes().position(|m| {
        m.pixel == pixel
            && m.width == width
            && m.height == height
            && if interval == 0 {
                m.fps == 60
            } else {
                interval.abs_diff(10_000_000 / m.fps as i64) <= 3000
            }
    })
}

/// Media Foundation mode ordering from the existing backend.
pub fn media_foundation_modes() -> impl Iterator<Item = Mode> {
    [PixelFormat::Nv12, PixelFormat::Yuy2, PixelFormat::Rgb32]
        .into_iter()
        .flat_map(|pixel| {
            [
                (1920, 1080),
                (1280, 720),
                (1440, 1080),
                (960, 720),
                (1080, 1080),
                (720, 720),
                (480, 480),
                (640, 480),
                (2400, 1080),
                (2340, 1080),
                (1600, 720),
                (1560, 720),
            ]
            .into_iter()
            .flat_map(move |(width, height)| {
                [60, 30].into_iter().map(move |fps| Mode {
                    pixel,
                    width,
                    height,
                    fps,
                })
            })
        })
}

pub fn find_mode(
    pixel: PixelFormat,
    width: usize,
    height: usize,
    numerator: u32,
    denominator: u32,
) -> Option<Mode> {
    if denominator == 0 {
        return None;
    }
    media_foundation_modes().find(|m| {
        m.pixel == pixel
            && m.width == width
            && m.height == height
            && numerator as u64 == m.fps as u64 * denominator as u64
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn mode_order_and_rates() {
        assert_eq!(media_foundation_modes().count(), 72);
        assert_eq!(
            media_foundation_modes().next().unwrap().pixel,
            PixelFormat::Nv12
        );
        assert!(find_mode(PixelFormat::Yuy2, 1280, 720, 60, 1).is_some());
        assert!(find_mode(PixelFormat::Yuy2, 1280, 720, 30000, 1001).is_none());
        assert_eq!(directshow_modes().count(), 48);
        assert_eq!(
            find_directshow_mode(PixelFormat::Rgb24BottomUp, 1920, 1080, 0),
            Some(24)
        );
        assert_eq!(
            find_directshow_mode(PixelFormat::Yuy2, 640, 480, 333_333),
            Some(15)
        );
        assert_eq!(find_directshow_mode(PixelFormat::Yuy2, 640, 480, -1), None);
    }
}
