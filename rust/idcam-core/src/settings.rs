use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum CameraFacing {
    #[default]
    Back,
    Front,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum StreamResolution {
    P720,
    #[default]
    P1080,
    P1440,
    P2160,
}

impl StreamResolution {
    pub fn size(self) -> (usize, usize) {
        match self {
            Self::P720 => (1280, 720),
            Self::P1080 => (1920, 1080),
            Self::P1440 => (2560, 1440),
            Self::P2160 => (3840, 2160),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum PreviewAspect {
    #[default]
    Ratio16x9,
    Ratio4x3,
    Native,
    Ratio1x1,
}

impl PreviewAspect {
    /// Native uses the phone screen ratio when it is available.
    pub fn ratio(self) -> Option<f64> {
        match self {
            Self::Ratio16x9 => Some(16.0 / 9.0),
            Self::Ratio4x3 => Some(4.0 / 3.0),
            Self::Ratio1x1 => Some(1.0),
            Self::Native => None,
        }
    }
}

pub fn full_size(target_height: usize, ratio: f64) -> Option<(usize, usize)> {
    if target_height < 2 || !ratio.is_finite() || !(1.0..=4.0).contains(&ratio) {
        return None;
    }
    let height = (target_height.min(2160).min((3840.0 / ratio) as usize) & !1).max(2);
    let width = ((height as f64 * ratio).round_ties_even() as usize & !1).min(3840);
    Some((width, height))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum ConnectionPreference {
    #[default]
    Usb,
    Wireless,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum LogVerbosity {
    Warning,
    #[default]
    Information,
    Debug,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum ThemeMode {
    #[default]
    Dark,
    Light,
    System,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
pub enum AppLanguage {
    #[default]
    Indonesian,
    English,
}

/// Field names and enum values match the existing JSON settings format.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct AppSettings {
    pub schema_version: u32,
    pub default_camera: CameraFacing,
    pub default_resolution: StreamResolution,
    pub default_frame_rate: i32,
    pub rotation: i32,
    pub mirror_image: bool,
    pub connection_preference: ConnectionPreference,
    pub log_verbosity: LogVerbosity,
    pub show_stream_info: bool,
    pub show_composition_grid: bool,
    pub show_connection_indicator: bool,
    pub overlay_color: String,
    pub theme_mode: ThemeMode,
    pub preview_aspect: PreviewAspect,
    pub allow_aspect_crop_fallback: bool,
    pub ui_scale_percent: i32,
    pub language: AppLanguage,
    pub virtual_camera_enabled: bool,
    pub filters: FilterSettings,
}

impl Default for AppSettings {
    fn default() -> Self {
        Self {
            schema_version: 3,
            default_camera: CameraFacing::Back,
            default_resolution: StreamResolution::P1080,
            default_frame_rate: 60,
            rotation: 0,
            mirror_image: false,
            connection_preference: ConnectionPreference::Usb,
            log_verbosity: LogVerbosity::Information,
            show_stream_info: true,
            show_composition_grid: false,
            show_connection_indicator: true,
            overlay_color: "#5CE1E6".into(),
            theme_mode: ThemeMode::Dark,
            preview_aspect: PreviewAspect::Ratio16x9,
            allow_aspect_crop_fallback: false,
            ui_scale_percent: 50,
            language: AppLanguage::Indonesian,
            virtual_camera_enabled: true,
            filters: FilterSettings::default(),
        }
    }
}

impl AppSettings {
    /// Replace invalid fields individually, retaining valid settings.
    pub fn validate(mut self) -> (Self, Vec<&'static str>) {
        let mut issues = Vec::new();
        self.schema_version = 3;
        if ![24, 30, 60].contains(&self.default_frame_rate) {
            self.default_frame_rate = 60;
            issues.push("DefaultFrameRate");
        }
        if ![0, 90, 180, 270].contains(&self.rotation) {
            self.rotation = 0;
            issues.push("Rotation");
        }
        if !(0..=100).contains(&self.ui_scale_percent) {
            self.ui_scale_percent = 50;
            issues.push("UiScalePercent");
        }
        if self.overlay_color.len() == 7
            && self.overlay_color.starts_with('#')
            && self.overlay_color.as_bytes()[1..]
                .iter()
                .all(u8::is_ascii_hexdigit)
        {
            self.overlay_color.make_ascii_uppercase();
        } else {
            self.overlay_color = "#5CE1E6".into();
            issues.push("OverlayColor");
        }
        let f = &mut self.filters;
        macro_rules! check {
            ($field:ident, $range:expr, $default:expr, $name:literal) => {
                if !$range.contains(&f.$field) {
                    f.$field = $default;
                    issues.push($name);
                }
            };
        }
        check!(brightness, -100..=100, 0, "Filters.Brightness");
        check!(contrast, 0..=200, 100, "Filters.Contrast");
        check!(saturation, 0..=200, 100, "Filters.Saturation");
        check!(temperature, -100..=100, 0, "Filters.Temperature");
        check!(sharpness, 0..=100, 0, "Filters.Sharpness");
        check!(gamma, 0.5..=2.0, 1.0, "Filters.Gamma");
        (self, issues)
    }
}

/// Image adjustments. Defaults preserve the input image.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct FilterSettings {
    pub brightness: i32,
    pub contrast: i32,
    pub saturation: i32,
    pub temperature: i32,
    pub sharpness: i32,
    pub gamma: f64,
}

impl Default for FilterSettings {
    fn default() -> Self {
        Self {
            brightness: 0,
            contrast: 100,
            saturation: 100,
            temperature: 0,
            sharpness: 0,
            gamma: 1.0,
        }
    }
}

impl FilterSettings {
    pub fn is_default(self) -> bool {
        self == Self::default()
    }

    pub fn has_color_adjustment(self) -> bool {
        self.brightness != 0
            || self.contrast != 100
            || self.saturation != 100
            || self.temperature != 0
            || self.gamma != 1.0
    }

    pub fn is_valid(self) -> bool {
        (-100..=100).contains(&self.brightness)
            && (0..=200).contains(&self.contrast)
            && (0..=200).contains(&self.saturation)
            && (-100..=100).contains(&self.temperature)
            && (0..=100).contains(&self.sharpness)
            && (0.5..=2.0).contains(&self.gamma)
    }

    /// Clamp UI input; NaN gamma uses the default.
    pub fn clamped(self) -> Self {
        Self {
            brightness: self.brightness.clamp(-100, 100),
            contrast: self.contrast.clamp(0, 200),
            saturation: self.saturation.clamp(0, 200),
            temperature: self.temperature.clamp(-100, 100),
            sharpness: self.sharpness.clamp(0, 100),
            gamma: if self.gamma.is_nan() {
                1.0
            } else {
                self.gamma.clamp(0.5, 2.0)
            },
        }
    }
}
