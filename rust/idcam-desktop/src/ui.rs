use super::Desktop;
use eframe::egui::{self, Align2, Color32, FontId, Pos2, Rect, Stroke, StrokeKind, Vec2};
use idcam_core::settings::CameraFacing;
use std::time::Duration;

pub(crate) const ACCENT: Color32 = Color32::from_rgb(0, 173, 181);
pub(crate) const SIGNAL: Color32 = Color32::from_rgb(79, 224, 214);
pub(crate) const PREVIEW: Color32 = Color32::from_rgb(20, 24, 29);

thread_local! {
    static LIGHT: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
}

fn palette(dark: (u8, u8, u8), light: (u8, u8, u8)) -> Color32 {
    let (r, g, b) = if LIGHT.get() { light } else { dark };
    Color32::from_rgb(r, g, b)
}

pub(crate) fn bg() -> Color32 {
    palette((34, 40, 49), (238, 242, 246))
}
pub(crate) fn panel() -> Color32 {
    palette((57, 62, 70), (255, 255, 255))
}
pub(crate) fn raised() -> Color32 {
    palette((67, 74, 83), (224, 231, 238))
}
pub(crate) fn line() -> Color32 {
    palette((75, 82, 92), (190, 201, 212))
}
pub(crate) fn text() -> Color32 {
    palette((238, 238, 238), (30, 39, 48))
}
pub(crate) fn muted_color() -> Color32 {
    palette((192, 199, 207), (75, 88, 101))
}

fn compact_scrollbars(style: &mut egui::Style) {
    // Keep scrollbars slim and inset, and hide them until the panel is hovered
    // or scrolled so they do not remain visible over the controls.
    style.spacing.scroll.floating = true;
    style.spacing.scroll.bar_width = 6.0;
    style.spacing.scroll.floating_width = 2.0;
    style.spacing.scroll.floating_allocated_width = 8.0;
    style.spacing.scroll.bar_inner_margin = 7.0;
    style.spacing.scroll.bar_outer_margin = 3.0;
    style.spacing.scroll.handle_min_length = 24.0;
    style.spacing.scroll.dormant_background_opacity = 0.0;
    style.spacing.scroll.dormant_handle_opacity = 0.0;
    style.spacing.scroll.active_background_opacity = 0.25;
    style.spacing.scroll.active_handle_opacity = 0.65;
}

pub(crate) fn apply_theme(ctx: &egui::Context, mode: idcam_core::settings::ThemeMode) {
    use idcam_core::settings::ThemeMode;
    let light = match mode {
        ThemeMode::Light => true,
        ThemeMode::Dark => false,
        ThemeMode::System => ctx.system_theme() == Some(egui::Theme::Light),
    };
    if LIGHT.replace(light) == light {
        return;
    }
    ctx.set_theme(if light {
        egui::Theme::Light
    } else {
        egui::Theme::Dark
    });
    let mut style = (*ctx.style()).clone();
    style.visuals = if light {
        egui::Visuals::light()
    } else {
        egui::Visuals::dark()
    };
    style.visuals.panel_fill = bg();
    style.visuals.window_fill = panel();
    style.visuals.window_stroke = Stroke::new(1.0_f32, line());
    style.visuals.widgets.noninteractive.bg_fill = panel();
    style.visuals.widgets.inactive.bg_fill = raised();
    style.visuals.widgets.inactive.bg_stroke = Stroke::new(1.0_f32, line());
    style.visuals.widgets.active.bg_fill = ACCENT;
    style.visuals.selection.bg_fill = ACCENT;
    style.visuals.override_text_color = Some(text());
    style.spacing.item_spacing = Vec2::new(8.0, 7.0);
    compact_scrollbars(&mut style);
    ctx.set_style(style);
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub enum SettingsTab {
    Streaming,
    Virtual,
    Display,
    Connection,
    About,
}

pub fn icon_rgba() -> (Vec<u8>, u32, u32) {
    let image = image::load_from_memory(include_bytes!("../../../assets/IDCam-preview-icon.png"))
        .expect("bundled IDCam icon")
        .to_rgba8();
    let (w, h) = image.dimensions();
    (image.into_raw(), w, h)
}

pub fn initialize(ctx: &egui::Context, app: &mut Desktop) {
    let mut fonts = egui::FontDefinitions::default();
    for (name, file, family) in [
        ("Segoe UI", "segoeui.ttf", egui::FontFamily::Proportional),
        (
            "Segoe UI Bold",
            "segoeuib.ttf",
            egui::FontFamily::Name("heading".into()),
        ),
    ] {
        if let Ok(bytes) = std::fs::read(std::path::Path::new("C:\\Windows\\Fonts").join(file)) {
            fonts.font_data.insert(
                name.into(),
                std::sync::Arc::new(egui::FontData::from_owned(bytes)),
            );
            fonts
                .families
                .entry(family)
                .or_default()
                .insert(0, name.into());
        }
    }
    let fallback = fonts.families[&egui::FontFamily::Proportional].clone();
    fonts
        .families
        .entry(egui::FontFamily::Name("heading".into()))
        .or_insert(fallback);
    ctx.set_fonts(fonts);
    let (rgba, w, h) = icon_rgba();
    let image = egui::ColorImage::from_rgba_unmultiplied([w as usize, h as usize], &rgba);
    app.icon = Some(ctx.load_texture("IDCam icon", image, egui::TextureOptions::LINEAR));
    let mut style = (*ctx.style()).clone();
    style.visuals = egui::Visuals::dark();
    style.visuals.panel_fill = bg();
    style.visuals.window_fill = panel();
    style.visuals.window_stroke = Stroke::new(1.0_f32, line());
    style.visuals.widgets.noninteractive.bg_fill = panel();
    style.visuals.widgets.inactive.bg_fill = raised();
    style.visuals.widgets.inactive.bg_stroke = Stroke::new(1.0_f32, line());
    style.visuals.widgets.hovered.bg_fill = Color32::from_rgb(77, 85, 95);
    style.visuals.widgets.active.bg_fill = ACCENT;
    style.visuals.selection.bg_fill = ACCENT;
    style.visuals.override_text_color = Some(text());
    style.spacing.item_spacing = Vec2::new(8.0, 7.0);
    compact_scrollbars(&mut style);
    ctx.set_style(style);
}

fn toggle(ui: &mut egui::Ui, value: &mut bool) {
    let (rect, response) = ui.allocate_exact_size(Vec2::new(42.0, 22.0), egui::Sense::click());
    if response.clicked() {
        *value = !*value;
    }
    let painter = ui.painter();
    painter.rect_filled(rect, 11.0, if *value { ACCENT } else { raised() });
    if !*value {
        painter.rect_stroke(
            rect,
            11.0,
            Stroke::new(1.0_f32, muted_color()),
            StrokeKind::Inside,
        );
    }
    let x = if *value {
        rect.right() - 11.0
    } else {
        rect.left() + 11.0
    };
    painter.circle_filled(
        Pos2::new(x, rect.center().y),
        7.5,
        if *value { PREVIEW } else { muted_color() },
    );
}

fn card(
    ui: &mut egui::Ui,
    width: f32,
    height: f32,
    title: &str,
    content: impl FnOnce(&mut egui::Ui),
) {
    ui.allocate_ui_with_layout(
        Vec2::new(width, height),
        egui::Layout::top_down(egui::Align::Min),
        |ui| {
            egui::Frame::new()
                .fill(panel())
                .stroke(Stroke::new(1.0_f32, line()))
                .corner_radius(8)
                .inner_margin(egui::Margin::symmetric(13, 11))
                .show(ui, |ui| {
                    ui.set_width((width - 26.0).max(60.0));
                    if title != "DEVICE" {
                        ui.label(egui::RichText::new(title).size(15.0).strong().color(text()));
                        ui.add_space(3.0);
                    }
                    let title_space = if title == "DEVICE" { 25.0 } else { 46.0 };
                    egui::ScrollArea::vertical()
                        .id_salt(("control_card_scroll", title))
                        .auto_shrink([false, false])
                        .max_height((height - title_space).max(90.0))
                        .show(ui, content);
                });
        },
    );
}

fn muted(ui: &mut egui::Ui, text: &str) {
    ui.label(egui::RichText::new(text).size(12.0).color(muted_color()));
}

impl Desktop {
    fn open_settings(&mut self, tab: SettingsTab) {
        self.settings_tab = tab;
        self.settings_position = None;
        self.settings_draft = self.preferences.clone();
        self.settings_draft.filters = self.filters;
        self.settings_draft.rotation = self.transform.rotation as i32;
        self.settings_draft.mirror_image = self.transform.mirror;
        self.settings_draft.preview_aspect = self.transform.aspect;
        self.settings_draft.default_camera = self.facing;
        self.settings_draft.show_composition_grid = self.grid;
        self.settings_draft.show_stream_info = self.show_info;
        self.settings_draft.show_connection_indicator = self.show_connection;
        self.settings_open = true;
    }

    fn controls(&mut self, ui: &mut egui::Ui) {
        let available = ui.available_width();
        let card_height = ui.available_height();
        let weights = [1.30, 1.30, 1.05, 1.45, 0.82];
        // Match the preview's right edge; only reserve space for the four card gaps.
        let unit = (available - 45.0) / weights.iter().sum::<f32>();
        let handle_center = Pos2::new(ui.max_rect().center().x, ui.min_rect().min.y - 6.0);
        ui.painter().rect_filled(
            Rect::from_center_size(handle_center, Vec2::new(48.0, 4.0)),
            2.0,
            muted_color(),
        );
        ui.horizontal_top(|ui| {
            card(ui, unit * weights[0], card_height, "DEVICE", |ui| {
                let connected = self
                    .adb_devices
                    .iter()
                    .find(|device| {
                        device.state == idcam_streaming::adb::DeviceState::Device
                            && !self.detached_devices.contains(&device.serial)
                    })
                    .map(|device| {
                        (
                            device.display_name().to_owned(),
                            device.kind(),
                            device.serial.clone(),
                        )
                    });
                ui.horizontal(|ui| {
                    let (badge, _) = ui.allocate_exact_size(Vec2::splat(36.0), egui::Sense::hover());
                    ui.painter().rect_filled(badge, 8.0, raised());
                    let cx = badge.center().x;
                    let cy = badge.center().y;
                    ui.painter().rect_stroke(
                        Rect::from_center_size(Pos2::new(cx, cy), Vec2::new(11.0, 19.0)),
                        2.0,
                        Stroke::new(1.6_f32, ACCENT),
                        StrokeKind::Inside,
                    );
                    ui.painter().circle_filled(Pos2::new(cx, cy + 7.0), 0.8, ACCENT);
                    ui.vertical(|ui| {
                        ui.label(egui::RichText::new("DEVICE").size(10.0).color(muted_color()));
                        ui.label(
                            egui::RichText::new(connected.as_ref().map_or("No phone yet", |(name, _, _)| name.as_str()))
                                .strong(),
                        );
                    });
                });
                ui.add_space(5.0);
                ui.horizontal(|ui| {
                    ui.colored_label(
                        if self.session.is_some() {
                            SIGNAL
                        } else {
                            muted_color()
                        },
                        "●",
                    );
                    muted(
                        ui,
                        if self.session.is_some() {
                            "Android camera stream"
                        } else if let Some((_, kind, _)) = connected.as_ref() {
                            if *kind == idcam_streaming::adb::DeviceKind::Usb {
                                "USB · Connected"
                            } else {
                                "Wi-Fi · Connected"
                            }
                        } else {
                            "USB and Wi-Fi"
                        },
                    );
                    let detached = self
                        .adb_devices
                        .iter()
                        .any(|device| self.detached_devices.contains(&device.serial));
                    let device_action = if connected.is_some() { "Disconnect" } else { "Connect" };
                    if ui.small_button(device_action).clicked() {
                        if let Some((_, _, serial)) = &connected {
                            if let Some(job) = &self.camera_start {
                                job.cancel.store(true, std::sync::atomic::Ordering::Release);
                            }
                            self.session = None;
                            self.camera_start = None;
                            self.clear_preview();
                            self.detached_devices.insert(serial.clone());
                            self.status = "Phone disconnected from IDCam".into();
                        } else if detached {
                            self.detached_devices.clear();
                            self.adb_next_scan = std::time::Instant::now();
                        } else {
                            self.open_settings(SettingsTab::Connection);
                        }
                    }
                });
                ui.add_space(5.0);
                let starting = self.camera_start.is_some();
                let canceling = self.camera_start.as_ref().is_some_and(|job| {
                    job.cancel.load(std::sync::atomic::Ordering::Acquire)
                });
                let label = if self.session.is_some() {
                    "Turn camera off"
                } else if starting {
                    if canceling { "Canceling…" } else { "Cancel" }
                } else {
                    "Turn camera on"
                };
                let ready = self.session.is_some()
                    || (starting && !canceling)
                    || (!starting
                        && self
                        .adb_devices
                        .iter()
                        .any(|device| device.state == idcam_streaming::adb::DeviceState::Device
                            && !self.detached_devices.contains(&device.serial)));
                let button = egui::Button::new(egui::RichText::new(label).color(PREVIEW))
                    .fill(ACCENT)
                    .corner_radius(6)
                    .min_size(Vec2::new(ui.available_width(), 38.0));
                if ui
                    .with_layout(egui::Layout::top_down(egui::Align::Center), |ui| {
                        ui.add_enabled(ready, button)
                    })
                    .inner
                    .clicked()
                {
                    if self.session.is_some() {
                        self.session = None;
                        self.clear_preview();
                        self.status = "Stopped".into();
                        tracing::info!("Video session stopped");
                    } else if starting {
                        self.restart_pending = false;
                        if let Some(job) = &self.camera_start {
                            job.cancel.store(true, std::sync::atomic::Ordering::Release);
                        }
                    } else if let Err(error) = self.start() {
                        tracing::warn!(kind = ?error.kind(), error = %error, "Video session failed to start");
                        self.status = error.to_string();
                    }
                }
                if let Some(session) = &self.session {
                    muted(
                        ui,
                        session
                            .camera_status
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .as_str(),
                    );
                }
            });
            card(ui, unit * weights[1], card_height, "Camera", |ui| {
                ui.horizontal(|ui| {
                    for (facing, label) in
                        [(CameraFacing::Back, "Back"), (CameraFacing::Front, "Front")]
                    {
                        let button = egui::Button::new(egui::RichText::new(label).color(
                            if self.facing == facing {
                                PREVIEW
                            } else {
                                text()
                            },
                        ))
                        .fill(if self.facing == facing {
                            ACCENT
                        } else {
                            raised()
                        })
                        .corner_radius(5);
                        if ui
                            .add_sized(
                                [((ui.available_width() - 8.0) / 2.0).max(40.0), 32.0],
                                button,
                            )
                            .clicked()
                        {
                            self.facing = facing;
                        }
                    }
                });
                ui.add_space(5.0);
                if let Some(session) = self.session.as_ref() {
                    let mut controls = session.camera_controls.lock().unwrap_or_else(|e| e.into_inner());
                    if ui.checkbox(&mut controls.torch_requested, "Flashlight").changed() {
                        controls.status = None;
                    }
                    if controls.torch != controls.torch_requested {
                        muted(ui, "Waiting for phone confirmation…");
                    }
                    if let Some(status) = controls.status.as_deref() {
                        muted(ui, status);
                    }
                    if controls.max_zoom_index > 0 {
                        let max = controls.max_zoom_index;
                        let ratio = crate::camera_controls::CameraControls::ratio(controls.native_zoom_requested);
                        ui.label(format!("Camera zoom {ratio:.1}x"));
                        ui.add(egui::Slider::new(&mut controls.native_zoom_requested, 0..=max).show_value(false));
                    }
                } else {
                    ui.add_enabled(false, egui::Checkbox::new(&mut false, "Flashlight"));
                    muted(ui, "Turn the camera on to use the flashlight.");
                }
                ui.add_space(7.0);
                ui.horizontal(|ui| {
                    ui.label("Zoom");
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        ui.label(format!("{:.1}x", self.zoom));
                    });
                });
                ui.add(egui::Slider::new(&mut self.zoom, 1.0..=4.0).show_value(false));
                muted(ui, "Digital zoom (preview and Virtual Camera)");
            });
            card(ui, unit * weights[2], card_height, "Image", |ui| {
                ui.horizontal(|ui| {
                    ui.label("Rotation");
                    egui::ComboBox::from_id_salt("rotation")
                        .selected_text(format!("{}°", self.transform.rotation))
                        .show_ui(ui, |ui| {
                            for r in [0, 90, 180, 270] {
                                ui.selectable_value(
                                    &mut self.transform.rotation,
                                    r,
                                    format!("{r}°"),
                                );
                            }
                        });
                });
                ui.checkbox(&mut self.transform.mirror, "Mirror image");
            });
            card(ui, unit * weights[3], card_height, "Filter", |ui| {
                ui.horizontal(|ui| {
                    ui.label(if self.filters_enabled { "ON" } else { "OFF" });
                    toggle(ui, &mut self.filters_enabled);
                });
                ui.add_enabled_ui(self.filters_enabled, |ui| {
                    egui::Grid::new("filter_grid")
                        .num_columns(2)
                        .spacing(Vec2::new(5.0, 2.0))
                        .show(ui, |ui| {
                            macro_rules! slider {
                                ($name:literal, $field:ident, $range:expr) => {{
                                    ui.label(egui::RichText::new($name).size(12.0));
                                    ui.add(
                                        egui::Slider::new(&mut self.filters.$field, $range)
                                            .show_value(true),
                                    );
                                    ui.end_row();
                                }};
                            }
                            slider!("Brightness", brightness, -100..=100);
                            slider!("Contrast", contrast, 0..=200);
                            slider!("Saturation", saturation, 0..=200);
                            slider!("Temperature", temperature, -100..=100);
                            slider!("Sharpness", sharpness, 0..=100);
                            slider!("Gamma", gamma, 0.5..=2.0);
                        });
                });
            });
            card(ui, unit * weights[4], card_height, "Settings", |ui| {
                if ui
                    .add_sized(
                        [ui.available_width(), 34.0],
                        egui::Button::new("⚙  Settings"),
                    )
                    .clicked()
                {
                    self.open_settings(SettingsTab::Streaming);
                }
            });
        });
    }

    fn footer(&mut self, ui: &mut egui::Ui) {
        ui.vertical_centered(|ui| {
            muted(
                ui,
                "Camera, rotation, and mirror choices are saved as defaults.",
            )
        });
    }

    fn preview(&self, ui: &mut egui::Ui) {
        let (rect, _) = ui.allocate_exact_size(ui.available_size(), egui::Sense::hover());
        let painter = ui.painter_at(rect);
        painter.rect_filled(rect, 10.0, PREVIEW);
        painter.rect_stroke(rect, 10.0, Stroke::new(1.0_f32, line()), StrokeKind::Inside);
        let inner = rect.shrink(16.0);
        if let Some((texture_id, dimensions)) = self.preview_view {
            let rgb =
                u32::from_str_radix(self.preferences.overlay_color.trim_start_matches('#'), 16)
                    .unwrap_or(0x5CE1E6);
            let overlay = Color32::from_rgb((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8);
            let size = Vec2::new(dimensions[0] as f32, dimensions[1] as f32);
            let scale = (inner.width() / size.x)
                .min(inner.height() / size.y)
                .max(0.0);
            let image_rect = Rect::from_center_size(inner.center(), size * scale);
            painter.image(
                texture_id,
                image_rect,
                Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0)),
                Color32::WHITE,
            );
            if self.grid {
                for f in [1.0 / 3.0, 2.0 / 3.0] {
                    let x = image_rect.left() + image_rect.width() * f;
                    let y = image_rect.top() + image_rect.height() * f;
                    painter.line_segment(
                        [
                            Pos2::new(x, image_rect.top()),
                            Pos2::new(x, image_rect.bottom()),
                        ],
                        Stroke::new(1.5_f32, overlay),
                    );
                    painter.line_segment(
                        [
                            Pos2::new(image_rect.left(), y),
                            Pos2::new(image_rect.right(), y),
                        ],
                        Stroke::new(1.5_f32, overlay),
                    );
                }
            }
            if self.show_info {
                painter.text(
                    image_rect.left_top() + Vec2::splat(10.0),
                    Align2::LEFT_TOP,
                    "●  Live Android camera",
                    FontId::proportional(13.0),
                    overlay,
                );
            }
            if self.show_connection {
                painter.text(
                    image_rect.right_top() + Vec2::new(-10.0, 10.0),
                    Align2::RIGHT_TOP,
                    "●  Android source",
                    FontId::proportional(13.0),
                    overlay,
                );
            }
        } else {
            let center = inner.center();
            if let Some(icon) = &self.icon {
                let icon_rect =
                    Rect::from_center_size(center - Vec2::new(0.0, 42.0), Vec2::splat(72.0));
                painter.image(
                    icon.id(),
                    icon_rect,
                    Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0)),
                    Color32::WHITE,
                );
            }
            let connected = self.adb_devices.iter().any(|device| {
                device.state == idcam_streaming::adb::DeviceState::Device
                    && !self.detached_devices.contains(&device.serial)
            });
            let (title, hint) = if self.status.starts_with("Camera stream ended:") {
                ("Camera stream ended", self.status.as_str())
            } else if self.camera_start.is_some() || self.session.is_some() {
                ("Turning on the camera...", "")
            } else if connected {
                (
                    "Phone connected",
                    "Android phone connected. Ready: press Turn camera on.",
                )
            } else if self.status.starts_with("Camera failed to start:") {
                ("Camera could not start", self.status.as_str())
            } else {
                (
                    "Connect your phone",
                    "With a USB cable and USB debugging enabled, or over Wi-Fi (open Settings).",
                )
            };
            painter.text(
                center + Vec2::new(0.0, 22.0),
                Align2::CENTER_CENTER,
                title,
                FontId::new(16.0, egui::FontFamily::Name("heading".into())),
                Color32::from_rgb(238, 238, 238),
            );
            if !hint.is_empty() {
                painter.text(
                    center + Vec2::new(0.0, 48.0),
                    Align2::CENTER_TOP,
                    hint,
                    FontId::proportional(14.0),
                    Color32::from_rgb(192, 199, 207),
                );
            }
        }
    }
}

impl eframe::App for Desktop {
    fn update(&mut self, ctx: &egui::Context, render: &mut eframe::Frame) {
        if !self.update_check_started {
            self.update_check_started = true;
            self.check_for_updates(ctx);
        }
        self.poll_update(ctx);
        self.poll_adb_scan();
        self.poll_wifi_action();
        self.poll_camera_start();
        let scale = 0.8 + (self.preferences.ui_scale_percent.clamp(0, 100) as f32 * 0.004);
        ctx.set_zoom_factor(scale);
        let repaint_after = if self.adb_scan.is_some() || self.camera_start.is_some() {
            Duration::from_millis(100)
        } else {
            self.adb_next_scan
                .saturating_duration_since(std::time::Instant::now())
        };
        ctx.request_repaint_after(repaint_after.max(Duration::from_millis(100)));
        apply_theme(ctx, self.preferences.theme_mode);
        self.update_frame(ctx, render);
        let footer_frame = egui::Frame::new()
            .fill(bg())
            .inner_margin(egui::Margin::symmetric(14, 0));
        egui::TopBottomPanel::bottom("footer")
            .frame(footer_frame)
            .exact_height(24.0)
            .show(ctx, |ui| self.footer(ui));
        // Match the WPF 12 px splitter row above the 216 px control row.
        let controls_frame = egui::Frame::new().fill(bg()).inner_margin(egui::Margin {
            left: 14,
            right: 14,
            top: 12,
            bottom: 4,
        });
        egui::TopBottomPanel::bottom("controls")
            .frame(controls_frame)
            .resizable(true)
            .default_height(232.0)
            .height_range(176.0..=436.0)
            .show(ctx, |ui| self.controls(ui));
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(bg()).inner_margin(egui::Margin {
                left: 14,
                right: 14,
                top: 14,
                bottom: 0,
            }))
            .show(ctx, |ui| self.preview(ui));
        if self.settings_open {
            self.settings_viewport(ctx);
        }
    }
}
