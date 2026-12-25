use idcam_core::settings::{
    full_size, AppSettings, FilterSettings, PreviewAspect, StreamResolution,
};

#[test]
fn defaults_and_legacy_json_round_trip() {
    let settings: AppSettings = serde_json::from_str(
        r#"{"DefaultResolution":"P720","PreviewAspect":"Ratio4x3","Filters":{"Brightness":20}}"#,
    )
    .unwrap();
    assert_eq!(settings.default_resolution, StreamResolution::P720);
    assert_eq!(settings.preview_aspect, PreviewAspect::Ratio4x3);
    assert_eq!(settings.filters.brightness, 20);
    assert_eq!(settings.default_frame_rate, 60);
    let json = serde_json::to_string(&settings).unwrap();
    assert!(json.contains("\"DefaultResolution\":\"P720\""));
    assert_eq!(
        serde_json::from_str::<AppSettings>(&json).unwrap(),
        settings
    );
}

#[test]
fn invalid_fields_are_replaced_individually() {
    let settings = AppSettings {
        default_frame_rate: 123,
        rotation: -90,
        ui_scale_percent: -1,
        overlay_color: "#abcDEF".into(),
        filters: FilterSettings {
            brightness: 200,
            contrast: 130,
            gamma: f64::NAN,
            ..Default::default()
        },
        ..Default::default()
    };
    let (clean, issues) = settings.validate();
    assert_eq!(clean.default_frame_rate, 60);
    assert_eq!(clean.rotation, 0);
    assert_eq!(clean.ui_scale_percent, 50);
    assert_eq!(clean.overlay_color, "#ABCDEF");
    assert_eq!(clean.filters.brightness, 0);
    assert_eq!(clean.filters.contrast, 130);
    assert_eq!(clean.filters.gamma, 1.0);
    assert_eq!(issues.len(), 5);
}

#[test]
fn aspect_sizes_are_even_and_bounded() {
    assert_eq!(PreviewAspect::Native.ratio(), None);
    assert_eq!(full_size(1080, 4.0 / 3.0), Some((1440, 1080)));
    assert_eq!(full_size(1080, f64::NAN), None);
    assert_eq!(full_size(1, 1.0), None);
    let (w, h) = full_size(5000, 4.0).unwrap();
    assert_eq!((w, h), (3840, 960));
}
