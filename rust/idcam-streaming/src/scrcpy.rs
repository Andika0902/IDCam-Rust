use idcam_core::settings::{CameraFacing, PreviewAspect, StreamResolution};
use std::fmt;

pub const SCRCPY_VERSION: &str = "5.0.1";
pub const SCRCPY_SERVER_FILE: &str = "scrcpy-server-v5.0.1";
pub const SCRCPY_SERVER_SHA256: &str =
    "764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536";
pub const DEVICE_SERVER_PATH: &str = "/data/local/tmp/idcam-scrcpy-server.jar";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DisplaySize {
    pub width: u32,
    pub height: u32,
}

impl DisplaySize {
    fn landscape(self) -> Option<Self> {
        if self.width < 2 || self.height < 2 || self.width > 10_000 || self.height > 10_000 {
            return None;
        }
        let size = Self {
            width: self.width.max(self.height),
            height: self.width.min(self.height),
        };
        ((size.width as f64 / size.height as f64) <= 4.0).then_some(size)
    }

    pub fn ratio(self) -> Option<String> {
        let size = self.landscape()?;
        let divisor = gcd(size.width, size.height);
        Some(format!(
            "{}:{}",
            size.width / divisor,
            size.height / divisor
        ))
    }
}

/// Parse `adb shell wm size` output. The override size wins when present.
pub fn parse_display_size(output: &str) -> Option<DisplaySize> {
    let mut physical = None;
    let mut overridden = None;
    for line in output.lines() {
        let line = line.trim();
        let (kind, value) = if let Some(value) = line.strip_prefix("Override size:") {
            (true, value.trim())
        } else if let Some(value) = line.strip_prefix("Physical size:") {
            (false, value.trim())
        } else {
            continue;
        };
        let Some((width, height)) = value.split_once('x') else {
            continue;
        };
        let Ok(width) = width.parse::<u32>() else {
            continue;
        };
        let Ok(height) = height.parse::<u32>() else {
            continue;
        };
        let Some(size) = (DisplaySize { width, height }).landscape() else {
            continue;
        };
        if kind {
            overridden = Some(size);
        } else {
            physical = Some(size);
        }
    }
    overridden.or(physical)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CameraStreamRequest {
    pub serial: String,
    pub camera: CameraFacing,
    pub resolution: StreamResolution,
    pub frame_rate: u32,
    pub aspect: PreviewAspect,
    pub display_size: Option<DisplaySize>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum RequestError {
    EmptySerial,
    InvalidFrameRate,
    InvalidScid,
    InvalidDisplaySize,
}

impl fmt::Display for RequestError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "invalid scrcpy request: {self:?}")
    }
}

impl std::error::Error for RequestError {}

pub fn bitrate_for(resolution: StreamResolution) -> u32 {
    match resolution {
        StreamResolution::P720 => 6_000_000,
        StreamResolution::P1080 => 10_000_000,
        StreamResolution::P1440 => 16_000_000,
        StreamResolution::P2160 => 25_000_000,
    }
}

pub fn build_arguments(
    request: &CameraStreamRequest,
    scid: u32,
) -> Result<Vec<String>, RequestError> {
    if request.serial.trim().is_empty() {
        return Err(RequestError::EmptySerial);
    }
    if !(1..=120).contains(&request.frame_rate) {
        return Err(RequestError::InvalidFrameRate);
    }
    if scid == 0 || scid > 0x7fff_ffff {
        return Err(RequestError::InvalidScid);
    }
    let (width, height) = request.resolution.size();
    let (aspect, max_size) = match request.aspect {
        PreviewAspect::Ratio1x1 => ("1:1", height as u32),
        PreviewAspect::Ratio4x3 => ("4:3", (height * 4 / 3) as u32),
        PreviewAspect::Ratio16x9 => ("16:9", width as u32),
        PreviewAspect::Native => match request.display_size {
            Some(display) => {
                let display = display
                    .landscape()
                    .ok_or(RequestError::InvalidDisplaySize)?;
                let max_height = (height as u32)
                    .min(2160)
                    .min(3840 * display.height / display.width)
                    & !1;
                let max_width = ((max_height as f64 * display.width as f64 / display.height as f64)
                    .round_ties_even() as u32)
                    .min(3840)
                    & !1;
                ("sensor", max_width)
            }
            None => ("sensor", width as u32),
        },
    };
    let facing = match request.camera {
        CameraFacing::Back => "back",
        CameraFacing::Front => "front",
    };
    Ok(vec![
        format!("scid={scid:08x}"),
        "log_level=info".into(),
        "video=true".into(),
        "audio=false".into(),
        "control=true".into(),
        "video_source=camera".into(),
        format!("camera_facing={facing}"),
        format!("camera_ar={aspect}"),
        format!("max_size={max_size}"),
        format!("camera_fps={}", request.frame_rate),
        "video_codec=h264".into(),
        format!("video_bit_rate={}", bitrate_for(request.resolution)),
        "tunnel_forward=true".into(),
        "raw_stream=true".into(),
        "send_dummy_byte=true".into(),
        "cleanup=false".into(),
    ])
}

fn gcd(mut a: u32, mut b: u32) -> u32 {
    while b != 0 {
        (a, b) = (b, a % b);
    }
    a
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn display_override_wins_and_orientation_is_normalized() {
        assert_eq!(
            parse_display_size("Physical size: 1080x2400\nOverride size: 720x1600"),
            Some(DisplaySize {
                width: 1600,
                height: 720
            })
        );
        assert_eq!(
            DisplaySize {
                width: 2400,
                height: 1080
            }
            .ratio()
            .as_deref(),
            Some("20:9")
        );
        assert_eq!(parse_display_size("Physical size: 0x0"), None);
    }

    #[test]
    fn builds_camera_capture_arguments() {
        let request = CameraStreamRequest {
            serial: "usb-1".into(),
            camera: CameraFacing::Front,
            resolution: StreamResolution::P1080,
            frame_rate: 60,
            aspect: PreviewAspect::Ratio4x3,
            display_size: None,
        };
        let args = build_arguments(&request, 0x42).unwrap();
        assert_eq!(
            build_arguments(&request, 0x8000_0001),
            Err(RequestError::InvalidScid)
        );
        assert!(args.contains(&"camera_facing=front".into()));
        assert!(args.contains(&"camera_ar=4:3".into()));
        assert!(args.contains(&"max_size=1440".into()));
        assert!(args.contains(&"video_bit_rate=10000000".into()));
        assert_eq!(bitrate_for(StreamResolution::P2160), 25_000_000);
    }

    #[test]
    fn rejects_invalid_requests() {
        let mut request = CameraStreamRequest {
            serial: " ".into(),
            camera: CameraFacing::Back,
            resolution: StreamResolution::P720,
            frame_rate: 60,
            aspect: PreviewAspect::Native,
            display_size: Some(DisplaySize {
                width: 0,
                height: 0,
            }),
        };
        assert_eq!(build_arguments(&request, 1), Err(RequestError::EmptySerial));
        request.serial = "device".into();
        assert_eq!(
            build_arguments(&request, 1),
            Err(RequestError::InvalidDisplaySize)
        );
        request.display_size = None;
        request.frame_rate = 121;
        assert_eq!(
            build_arguments(&request, 1),
            Err(RequestError::InvalidFrameRate)
        );
    }
}
