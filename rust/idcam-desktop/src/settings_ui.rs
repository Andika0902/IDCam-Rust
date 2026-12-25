use super::{ui, Desktop};
use eframe::egui::{self, Color32, RichText, Stroke, Vec2};
use idcam_core::settings::{AppLanguage, AppSettings, LogVerbosity, StreamResolution, ThemeMode};
use std::sync::atomic::Ordering;

use ui::{SettingsTab, ACCENT};

fn note(ui: &mut egui::Ui, text: &str) {
    ui.label(RichText::new(text).size(13.0).color(ui::muted_color()));
}

fn text_input(ui: &mut egui::Ui, value: &mut String, hint: &str, width: f32, password: bool) {
    ui.scope(|ui| {
        let visuals = ui.visuals_mut();
        for widget in [
            &mut visuals.widgets.inactive,
            &mut visuals.widgets.hovered,
            &mut visuals.widgets.active,
        ] {
            widget.corner_radius = egui::CornerRadius::same(6);
            widget.bg_fill = ui::panel();
            widget.bg_stroke = Stroke::new(1.0_f32, Color32::from_rgb(152, 162, 173));
        }
        visuals.widgets.active.bg_stroke = Stroke::new(1.0_f32, ACCENT);
        let edit = egui::TextEdit::singleline(value)
            .hint_text(hint)
            .desired_width(width)
            .margin(Vec2::new(12.0, 7.0))
            .background_color(ui::panel())
            .text_color(ui::text())
            .password(password);
        ui.add_sized([width, 36.0], edit);
    });
}

fn primary_action(ui: &mut egui::Ui, label: &str) -> egui::Response {
    ui.add(
        egui::Button::new(RichText::new(label).size(14.0).strong().color(ui::bg()))
            .fill(ACCENT)
            .corner_radius(6)
            .min_size(Vec2::new(0.0, 38.0)),
    )
}

fn secondary_action(ui: &mut egui::Ui, label: &str) -> egui::Response {
    ui.add(
        egui::Button::new(RichText::new(label).size(14.0).strong().color(ui::text()))
            .fill(ui::raised())
            .corner_radius(6)
            .min_size(Vec2::new(0.0, 38.0)),
    )
}

fn heading(ui: &mut egui::Ui, title: &str, subtitle: &str) {
    ui.label(
        RichText::new(title)
            .size(23.0)
            .family(egui::FontFamily::Name("heading".into()))
            .color(ui::text()),
    );
    ui.add_space(3.0);
    note(ui, subtitle);
    ui.add_space(5.0);
    ui.separator();
    ui.add_space(4.0);
}

fn section(ui: &mut egui::Ui, title: &str) {
    ui.label(RichText::new(title).size(16.0).strong().color(ui::text()));
    ui.add_space(8.0);
}

fn switch(ui: &mut egui::Ui, value: &mut bool) {
    let (rect, response) = ui.allocate_exact_size(Vec2::new(42.0, 22.0), egui::Sense::click());
    if response.clicked() {
        *value = !*value;
    }
    let painter = ui.painter();
    painter.rect_filled(rect, 11.0, if *value { ACCENT } else { ui::raised() });
    if !*value {
        painter.rect_stroke(
            rect,
            11.0,
            Stroke::new(1.0_f32, ui::muted_color()),
            egui::StrokeKind::Inside,
        );
    }
    painter.circle_filled(
        egui::pos2(
            if *value {
                rect.right() - 11.0
            } else {
                rect.left() + 11.0
            },
            rect.center().y,
        ),
        7.5,
        if *value { ui::bg() } else { ui::muted_color() },
    );
}

fn switch_row(ui: &mut egui::Ui, label: &str, value: &mut bool) {
    ui.horizontal(|ui| {
        ui.label(label);
        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
            switch(ui, value)
        });
    });
}

fn gap_rule(ui: &mut egui::Ui) {
    ui.add_space(14.0);
    ui.separator();
    ui.add_space(14.0);
}

fn choice<T: PartialEq + Copy>(ui: &mut egui::Ui, id: &str, value: &mut T, values: &[(T, &str)]) {
    let label = values
        .iter()
        .find(|(v, _)| v == value)
        .map_or("", |(_, s)| *s);
    ui.scope(|ui| {
        ui.spacing_mut().interact_size.y = 35.0;
        ui.spacing_mut().button_padding = Vec2::new(12.0, 8.0);
        egui::ComboBox::from_id_salt(id)
            .width(ui.available_width())
            .selected_text(label)
            .show_ui(ui, |ui| {
                for (item, text) in values {
                    ui.selectable_value(value, *item, *text);
                }
            });
    });
}

fn field_row(ui: &mut egui::Ui, label: &str, content: impl FnOnce(&mut egui::Ui)) {
    ui.horizontal_top(|ui| {
        let field_width = (ui.available_width() * 0.55).min(320.0);
        let label_width = (ui.available_width() - field_width - 8.0).max(80.0);
        ui.allocate_ui(Vec2::new(label_width, 35.0), |ui| {
            ui.set_min_width(label_width);
            ui.add_space(7.0);
            ui.label(label);
        });
        ui.allocate_ui_with_layout(
            Vec2::new(field_width, 35.0),
            egui::Layout::top_down(egui::Align::Min),
            |ui| {
                ui.set_width(field_width);
                content(ui);
            },
        );
    });
}

#[derive(Clone, Copy)]
enum NavIcon {
    Video,
    Camera,
    Display,
    Connection,
    About,
}

fn draw_nav_icon(painter: &egui::Painter, center: egui::Pos2, icon: NavIcon, color: Color32) {
    let stroke = Stroke::new(1.6_f32, color);
    match icon {
        NavIcon::Video => {
            let body = egui::Rect::from_center_size(center, Vec2::new(14.0, 11.0));
            painter.rect_stroke(body, 2.0, stroke, egui::StrokeKind::Middle);
            painter.line_segment(
                [
                    center + Vec2::new(7.0, -3.0),
                    center + Vec2::new(10.0, -5.0),
                ],
                stroke,
            );
            painter.line_segment(
                [
                    center + Vec2::new(10.0, -5.0),
                    center + Vec2::new(10.0, 5.0),
                ],
                stroke,
            );
            painter.line_segment(
                [center + Vec2::new(10.0, 5.0), center + Vec2::new(7.0, 3.0)],
                stroke,
            );
        }
        NavIcon::Camera => {
            painter.circle_stroke(center, 8.0, stroke);
            painter.circle_stroke(center, 3.5, stroke);
        }
        NavIcon::Display => {
            painter.rect_stroke(
                egui::Rect::from_center_size(center - Vec2::new(0.0, 1.0), Vec2::new(17.0, 12.0)),
                2.0,
                stroke,
                egui::StrokeKind::Middle,
            );
            painter.line_segment(
                [center + Vec2::new(0.0, 5.0), center + Vec2::new(0.0, 8.0)],
                stroke,
            );
            painter.line_segment(
                [center + Vec2::new(-5.0, 8.0), center + Vec2::new(5.0, 8.0)],
                stroke,
            );
        }
        NavIcon::Connection => {
            painter.circle_stroke(center + Vec2::new(-4.0, 0.0), 4.5, stroke);
            painter.circle_stroke(center + Vec2::new(4.0, 0.0), 4.5, stroke);
            painter.line_segment(
                [center + Vec2::new(-2.0, 0.0), center + Vec2::new(2.0, 0.0)],
                stroke,
            );
        }
        NavIcon::About => {
            painter.circle_stroke(center, 8.0, stroke);
            painter.circle_filled(center + Vec2::new(0.0, -3.0), 1.0, color);
            painter.line_segment(
                [center + Vec2::new(0.0, 0.0), center + Vec2::new(0.0, 4.0)],
                stroke,
            );
        }
    }
}

fn nav_button(ui: &mut egui::Ui, selected: bool, icon: NavIcon, label: &str) -> bool {
    let (rect, response) = ui.allocate_exact_size(Vec2::new(174.0, 36.0), egui::Sense::click());
    let fill = if selected {
        Color32::from_rgb(48, 86, 170)
    } else if response.hovered() {
        ui::panel()
    } else {
        Color32::TRANSPARENT
    };
    let color = if selected { Color32::WHITE } else { ui::text() };
    let painter = ui.painter();
    painter.rect_filled(rect, 8.0, fill);
    draw_nav_icon(
        painter,
        rect.left_center() + Vec2::new(18.0, 0.0),
        icon,
        color,
    );
    painter.text(
        rect.left_center() + Vec2::new(39.0, 0.0),
        egui::Align2::LEFT_CENTER,
        label,
        egui::FontId::proportional(14.0),
        color,
    );
    response.clicked()
}

fn connection_card(
    ui: &mut egui::Ui,
    icon: ConnectionIcon,
    title: &str,
    intro: &str,
    content: impl FnOnce(&mut egui::Ui),
) {
    egui::Frame::new()
        .stroke(Stroke::new(1.0_f32, ui::line()))
        .corner_radius(10)
        .inner_margin(20)
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                egui::Frame::new()
                    .fill(ui::raised())
                    .corner_radius(10)
                    .inner_margin(0)
                    .show(ui, |ui| {
                        let (rect, _) =
                            ui.allocate_exact_size(Vec2::splat(40.0), egui::Sense::hover());
                        draw_connection_icon(ui.painter(), rect, icon);
                    });
                ui.vertical(|ui| {
                    ui.label(RichText::new(title).size(17.0).strong());
                    note(ui, intro);
                });
            });
            ui.add_space(12.0);
            content(ui);
        });
}

#[derive(Clone, Copy)]
enum ConnectionIcon {
    Usb,
    Wifi,
}

fn draw_connection_icon(painter: &egui::Painter, rect: egui::Rect, icon: ConnectionIcon) {
    let center = rect.center();
    let stroke = Stroke::new(2.0_f32, ACCENT);
    match icon {
        ConnectionIcon::Usb => {
            let top = center.y - 12.0;
            let mid = center.y + 1.0;
            painter.line_segment(
                [
                    egui::pos2(center.x, center.y + 13.0),
                    egui::pos2(center.x, top),
                ],
                stroke,
            );
            painter.line_segment(
                [
                    egui::pos2(center.x, mid),
                    egui::pos2(center.x - 9.0, mid - 6.0),
                ],
                stroke,
            );
            painter.line_segment(
                [
                    egui::pos2(center.x, mid),
                    egui::pos2(center.x + 9.0, mid - 6.0),
                ],
                stroke,
            );
            painter.line_segment(
                [
                    egui::pos2(center.x - 9.0, mid - 6.0),
                    egui::pos2(center.x - 9.0, mid - 10.0),
                ],
                stroke,
            );
            painter.circle_stroke(egui::pos2(center.x - 9.0, mid - 12.0), 2.0, stroke);
            painter.rect_stroke(
                egui::Rect::from_center_size(
                    egui::pos2(center.x + 9.0, mid - 9.0),
                    Vec2::splat(5.0),
                ),
                0,
                stroke,
                egui::StrokeKind::Inside,
            );
            painter.add(egui::Shape::convex_polygon(
                vec![
                    egui::pos2(center.x, top - 4.0),
                    egui::pos2(center.x - 4.0, top + 2.0),
                    egui::pos2(center.x + 4.0, top + 2.0),
                ],
                ACCENT,
                Stroke::NONE,
            ));
            painter.rect_stroke(
                egui::Rect::from_center_size(
                    egui::pos2(center.x, center.y + 13.0),
                    Vec2::new(8.0, 4.0),
                ),
                1,
                stroke,
                egui::StrokeKind::Inside,
            );
        }
        ConnectionIcon::Wifi => {
            for radius in [14.0, 9.0, 4.0] {
                let points = (0..=20)
                    .map(|step| {
                        let angle = std::f32::consts::PI * (1.17 + 0.66 * step as f32 / 20.0);
                        egui::pos2(
                            center.x + radius * angle.cos(),
                            center.y + 8.0 + radius * angle.sin(),
                        )
                    })
                    .collect();
                painter.add(egui::Shape::line(points, stroke));
            }
            painter.circle_filled(egui::pos2(center.x, center.y + 10.0), 1.8, ACCENT);
        }
    }
}

fn status_row(ui: &mut egui::Ui, label: &str, value: &str) {
    ui.horizontal(|ui| {
        ui.allocate_ui(Vec2::new(110.0, 20.0), |ui| {
            ui.label(RichText::new(label).size(12.0).color(ui::muted_color()));
        });
        ui.label(RichText::new(value).size(12.0));
    });
}

fn tutorial(ui: &mut egui::Ui, title: &str, steps: &[(&str, &[&str])], note_text: &str) {
    egui::CollapsingHeader::new(title)
        .id_salt(("connection-tutorial", title))
        .show(ui, |ui| {
            for (index, (step, details)) in steps.iter().enumerate() {
                egui::CollapsingHeader::new(format!("{}. {step}", index + 1))
                    .id_salt(("connection-tutorial-step", title, index))
                    .show(ui, |ui| {
                        for detail in *details {
                            ui.horizontal_top(|ui| {
                                ui.label("•");
                                note(ui, detail);
                            });
                        }
                    });
            }
            ui.add_space(8.0);
            egui::Frame::new()
                .fill(ui::raised())
                .corner_radius(6)
                .inner_margin(10)
                .show(ui, |ui| note(ui, note_text));
        });
}

impl Desktop {
    pub(crate) fn settings_viewport(&mut self, ctx: &egui::Context) {
        let position = *self.settings_position.get_or_insert_with(|| {
            ctx.input(|i| i.viewport().outer_rect)
                .map(|rect| rect.center() - Vec2::new(470.0, 350.0))
                .unwrap_or(egui::pos2(80.0, 60.0))
        });
        let builder = egui::ViewportBuilder::default()
            .with_title("IDCam — Settings")
            .with_position(position)
            .with_inner_size([980.0, 700.0])
            .with_min_inner_size([820.0, 560.0]);
        ctx.show_viewport_immediate(
            egui::ViewportId::from_hash_of("idcam-settings"),
            builder,
            |ctx, class| {
                if class == egui::ViewportClass::Embedded {
                    egui::Window::new("IDCam — Settings")
                        .show(ctx, |ui| self.settings_contents(ui));
                } else {
                    if ctx.input(|i| i.viewport().close_requested()) {
                        self.settings_open = false;
                    }
                    egui::CentralPanel::default()
                        .frame(egui::Frame::new().fill(ui::bg()).inner_margin(20))
                        .show(ctx, |ui| self.settings_contents(ui));
                }
                if !self.settings_open && class != egui::ViewportClass::Embedded {
                    ctx.send_viewport_cmd(egui::ViewportCommand::Close);
                }
            },
        );
    }

    fn settings_contents(&mut self, ui: &mut egui::Ui) {
        let height = ui.available_height().max(460.0);
        ui.horizontal_top(|ui| {
            ui.allocate_ui_with_layout(
                Vec2::new(190.0, height),
                egui::Layout::top_down(egui::Align::Min),
                |ui| {
                    egui::Frame::new()
                        .fill(ui::bg())
                        .corner_radius(6)
                        .inner_margin(8)
                        .show(ui, |ui| {
                            ui.spacing_mut().item_spacing.y = 2.0;
                            for (tab, icon, label) in [
                                (SettingsTab::Streaming, NavIcon::Video, "Streaming Quality"),
                                (SettingsTab::Virtual, NavIcon::Camera, "Virtual Camera"),
                                (SettingsTab::Display, NavIcon::Display, "Display"),
                                (SettingsTab::Connection, NavIcon::Connection, "Connection"),
                                (SettingsTab::About, NavIcon::About, "About"),
                            ] {
                                if nav_button(ui, self.settings_tab == tab, icon, label) {
                                    self.settings_tab = tab;
                                }
                            }
                        });
                },
            );
            ui.add_space(8.0);
            let width = ui.available_width().max(300.0);
            ui.allocate_ui_with_layout(
                Vec2::new(width, height),
                egui::Layout::top_down(egui::Align::Min),
                |ui| {
                    egui::Frame::new()
                        .fill(ui::panel())
                        .stroke(Stroke::new(1.0_f32, ui::line()))
                        .corner_radius(10)
                        .inner_margin(24)
                        .show(ui, |ui| {
                            ui.set_width((width - 48.0).max(240.0));
                            egui::ScrollArea::vertical()
                                .id_salt(("settings-page", self.settings_tab))
                                .max_height(height - 105.0)
                                .auto_shrink([false, false])
                                .show(ui, |ui| {
                                    self.settings_page(ui);
                                });
                        });
                    ui.add_space(7.0);
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if ui
                            .add_sized(
                                [126.0, 38.0],
                                egui::Button::new(RichText::new("Save changes").color(ui::bg()))
                                    .fill(ACCENT)
                                    .corner_radius(7),
                            )
                            .clicked()
                        {
                            self.apply_settings_draft();
                        }
                        if ui
                            .add_sized(
                                [142.0, 38.0],
                                egui::Button::new("Restore defaults")
                                    .fill(ui::raised())
                                    .corner_radius(7),
                            )
                            .clicked()
                        {
                            self.settings_draft = AppSettings::default();
                        }
                    });
                },
            );
        });
    }

    fn settings_page(&mut self, ui: &mut egui::Ui) {
        match self.settings_tab {
            SettingsTab::Streaming => {
                heading(ui, "Streaming Quality", "Set your camera resolution and frame rate. Active streams restart automatically when saved.");
                ui.label("Resolution");
                choice(
                    ui,
                    "resolution",
                    &mut self.settings_draft.default_resolution,
                    &[
                        (StreamResolution::P720, "720p  (1280×720)"),
                        (StreamResolution::P1080, "1080p  (1920×1080)"),
                        (StreamResolution::P1440, "1440p  (2560×1440)"),
                        (StreamResolution::P2160, "2160p  (3840×2160)"),
                    ],
                );
                ui.add_space(16.0);
                ui.label("Frame rate");
                choice(
                    ui,
                    "fps",
                    &mut self.settings_draft.default_frame_rate,
                    &[(24, "24 FPS"), (30, "30 FPS"), (60, "60 FPS")],
                );
                gap_rule(ui);
                section(ui, "Saved configuration");
                let (w, h) = self.settings_draft.default_resolution.size();
                ui.label(format!(
                    "{w}×{h}, {} FPS",
                    self.settings_draft.default_frame_rate
                ));
                ui.add_space(8.0);
                note(ui, "Changes restart the active stream automatically.");
            }
            SettingsTab::Virtual => {
                heading(
                    ui,
                    "Virtual Camera",
                    "Show the camera as IDCam Virtual Camera in video apps.",
                );
                ui.label("Turn on automatically with the camera");
                switch_row(
                    ui,
                    "Enable virtual camera output",
                    &mut self.settings_draft.virtual_camera_enabled,
                );
                note(ui, "Output follows the selected streaming configuration.");
                gap_rule(ui);
                section(ui, "Virtual camera driver");
                note(
                    ui,
                    "Driver registration is managed by the original IDCam installation.",
                );
                if let Some(session) = &self.session {
                    note(
                        ui,
                        &session
                            .camera_status
                            .lock()
                            .unwrap_or_else(|e| e.into_inner()),
                    );
                }
            }
            SettingsTab::Display => {
                heading(
                    ui,
                    "Display",
                    "Adjust the visual preferences and layout of the IDCam interface.",
                );
                section(ui, "Theme");
                field_row(ui, "Theme Mode", |ui| {
                    choice(
                        ui,
                        "theme",
                        &mut self.settings_draft.theme_mode,
                        &[
                            (ThemeMode::System, "Windows system"),
                            (ThemeMode::Dark, "Dark"),
                            (ThemeMode::Light, "Light"),
                        ],
                    );
                });
                gap_rule(ui);
                section(ui, "Camera Preview");
                field_row(ui, "Preview & Virtual Camera Aspect Ratio", |ui| {
                    use idcam_core::settings::PreviewAspect;
                    ui.horizontal(|ui| {
                        let button_width = ((ui.available_width() - 24.0) / 4.0).min(72.0);
                        for (value, label) in [
                            (PreviewAspect::Ratio1x1, "1:1"),
                            (PreviewAspect::Ratio4x3, "4:3"),
                            (PreviewAspect::Ratio16x9, "16:9"),
                            (PreviewAspect::Native, "FULL"),
                        ] {
                            let selected = self.settings_draft.preview_aspect == value;
                            if ui
                                .add_sized(
                                    [button_width, 34.0],
                                    egui::Button::new(label)
                                        .fill(if selected { ACCENT } else { ui::raised() })
                                        .corner_radius(6),
                                )
                                .clicked()
                            {
                                self.settings_draft.preview_aspect = value;
                            }
                        }
                    });
                });
                note(ui, "FULL uses the source aspect ratio. If the capture size is unavailable, cropping can be enabled below.");
                switch_row(
                    ui,
                    "Allow cropping if the camera ratio is unavailable",
                    &mut self.settings_draft.allow_aspect_crop_fallback,
                );
                ui.add_space(12.0);
                field_row(ui, "Show Overlays", |ui| {
                    switch_row(
                        ui,
                        "FPS & Resolution Info",
                        &mut self.settings_draft.show_stream_info,
                    );
                    switch_row(
                        ui,
                        "Connection Indicator",
                        &mut self.settings_draft.show_connection_indicator,
                    );
                    switch_row(
                        ui,
                        "Composition Grid (3x3)",
                        &mut self.settings_draft.show_composition_grid,
                    );
                });
                ui.add_space(8.0);
                ui.horizontal(|ui| {
                    ui.label("Overlay Color");
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        let hex = self.settings_draft.overlay_color.trim_start_matches('#');
                        let rgb = u32::from_str_radix(hex, 16).unwrap_or(0x5CE1E6);
                        let mut color =
                            Color32::from_rgb((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8);
                        if egui::color_picker::color_edit_button_srgba(
                            ui,
                            &mut color,
                            egui::color_picker::Alpha::Opaque,
                        )
                        .changed()
                        {
                            self.settings_draft.overlay_color =
                                format!("#{:02X}{:02X}{:02X}", color.r(), color.g(), color.b());
                        }
                    });
                });
                gap_rule(ui);
                section(ui, "General Interface");
                field_row(ui, "Log verbosity", |ui| {
                    choice(
                        ui,
                        "verbosity",
                        &mut self.settings_draft.log_verbosity,
                        &[
                            (LogVerbosity::Warning, "Warning"),
                            (LogVerbosity::Information, "Information"),
                            (LogVerbosity::Debug, "Debug"),
                        ],
                    );
                });
                ui.add_space(12.0);
                field_row(ui, "UI Scale", |ui| {
                    ui.horizontal(|ui| {
                        let slider_width = (ui.available_width() - 56.0).max(70.0);
                        ui.add_sized(
                            [slider_width, 28.0],
                            egui::Slider::new(&mut self.settings_draft.ui_scale_percent, 0..=100)
                                .show_value(false),
                        );
                        ui.label(format!("{}%", self.settings_draft.ui_scale_percent));
                    });
                });
                ui.add_space(10.0);
                field_row(ui, "Language", |ui| {
                    choice(
                        ui,
                        "language",
                        &mut self.settings_draft.language,
                        &[
                            (AppLanguage::Indonesian, "Indonesia"),
                            (AppLanguage::English, "English"),
                        ],
                    );
                });
            }
            SettingsTab::Connection => {
                heading(
                    ui,
                    "Connection",
                    "Set up the Android device connection over USB or Wi-Fi.",
                );
                let usb_steps: [(&str, &[&str]); 5] = [
                    (
                        "Turn on Developer options on the Android phone.",
                        &[
                            "Open Settings.",
                            "Go to About phone.",
                            "Tap Build number several times until Developer options is turned on.",
                            "Menu names may differ by Android version and manufacturer.",
                        ],
                    ),
                    (
                        "Turn on USB Debugging.",
                        &[
                            "Open Additional settings or System.",
                            "Go to Developer options.",
                            "Turn on USB Debugging.",
                        ],
                    ),
                    (
                        "Connect the phone to the computer.",
                        &[
                            "Use a USB cable that supports data transfer.",
                            "Make sure the phone is turned on and unlocked.",
                        ],
                    ),
                    (
                        "Grant debugging permission.",
                        &[
                            "Check which computer is requesting access.",
                            "Choose Allow on the phone.",
                        ],
                    ),
                    (
                        "Check the connection status in IDCam.",
                        &[
                            "Wait until the device is detected.",
                            "The device status appears above when connected.",
                        ],
                    ),
                ];
                connection_card(
                    ui,
                    ConnectionIcon::Usb,
                    "USB connection",
                    "Connect your Android phone directly to the computer with a USB cable.",
                    |ui| {
                        status_row(ui, "Device status", &self.adb_status);
                        for device in &self.adb_devices {
                            status_row(ui, "Detected device", device.display_name());
                        }
                        tutorial(ui, "USB tutorial, 5 steps", &usb_steps, "If the device is not detected, check the USB cable, USB port, debugging permission, and device driver.");
                    },
                );
                ui.add_space(12.0);

                let wifi_steps: [(&str, &[&str]); 6] = [
                    (
                        "Make sure both devices are on the same local Wi-Fi network.",
                        &[],
                    ),
                    (
                        "Turn on Developer options.",
                        &[
                            "Open the phone's Settings.",
                            "Go to About phone.",
                            "Tap Build number several times until Developer options is turned on.",
                        ],
                    ),
                    (
                        "Turn on Wireless Debugging.",
                        &[
                            "Open Developer options.",
                            "Find and turn on Wireless Debugging.",
                            "Allow the connection if Android shows a confirmation.",
                        ],
                    ),
                    (
                        "Open Pair device with pairing code.",
                        &[
                            "Android shows the IP address, pairing port, and pairing code.",
                            "Enter those details in the IDCam connection page.",
                        ],
                    ),
                    (
                        "Complete pairing.",
                        &[
                            "Enter the pairing information in the controls below.",
                            "Wait until pairing finishes.",
                        ],
                    ),
                    (
                        "Connect the device.",
                        &[
                            "After pairing, connect through Wireless Debugging.",
                            "The device status appears above.",
                        ],
                    ),
                ];
                connection_card(ui, ConnectionIcon::Wifi, "Wi-Fi connection", "Connect the Android device and computer over a Wi-Fi network using Android's Wireless Debugging feature.", |ui| {
                    status_row(ui, "Connection", "No device yet");
                    status_row(ui, "IP address", "—");
                    status_row(ui, "Connection port", "—");
                    status_row(ui, "ADB status", &self.adb_status);
                    status_row(ui, "Pairing status", "Not done in this session");
                    status_row(ui, "Connection status", "No operation yet");
                    tutorial(ui, "Wi-Fi tutorial, 6 steps", &wifi_steps, "Pairing and connecting are separate stages. The pairing port can differ from the connection port.");
                    ui.add_space(12.0);
                    ui.separator();
                    section(ui, "Wireless Debugging, Android 11 or newer");
                    note(ui, "On the phone, open Developer options and Wireless Debugging, then choose Pair device with pairing code. Enter the address and pairing port shown, then enter the connection port shown by Wireless Debugging after pairing.");
                    ui.add_space(8.0);
                    ui.horizontal(|ui| {
                        let host_width = (ui.available_width() - 215.0).max(150.0);
                        text_input(ui, &mut self.wifi_host, "IP address", host_width, false);
                        text_input(ui, &mut self.wifi_pair_port, "Pairing port", 90.0, false);
                        text_input(ui, &mut self.wifi_pair_code, "Pairing code", 105.0, true);
                    });
                    let busy = self.wifi_action.is_some();
                    if ui
                        .add_enabled_ui(!busy, |ui| primary_action(ui, "Pair device"))
                        .inner
                        .clicked()
                    {
                        self.start_wifi_action(super::WifiAction::Pair);
                    }
                    ui.add_space(8.0);
                    section(ui, "Connect or disconnect");
                    ui.horizontal(|ui| {
                        let port_width = (ui.available_width() - 155.0).max(150.0);
                        let can_disconnect = self.wifi_status == "Connected over Wi-Fi.";
                        text_input(
                            ui,
                            &mut self.wifi_connect_port,
                            "Wireless debugging port",
                            port_width,
                            false,
                        );
                        if ui
                            .add_enabled_ui(!busy, |ui| primary_action(ui, "Connect"))
                            .inner
                            .clicked()
                        {
                            self.start_wifi_action(super::WifiAction::Connect);
                        }
                        if ui
                            .add_enabled_ui(!busy && can_disconnect, |ui| {
                                secondary_action(ui, "Disconnect")
                            })
                            .inner
                            .clicked()
                        {
                            self.start_wifi_action(super::WifiAction::Disconnect);
                        }
                    });
                    note(ui, &self.wifi_status);
                });
            }
            SettingsTab::About => {
                heading(ui, "About", "Application information and components.");
                ui.horizontal(|ui| {
                    if let Some(icon) = &self.icon {
                        ui.image((icon.id(), Vec2::splat(64.0)));
                    }
                    ui.vertical_centered_justified(|ui| {
                        ui.label(RichText::new("IDCam").size(28.0).strong());
                        note(ui, concat!("Version ", env!("CARGO_PKG_VERSION")));
                    });
                });
                ui.add_space(18.0);
                section(ui, "Updates");
                note(ui, &self.update_status);
                ui.horizontal(|ui| {
                    let update_busy = self.update_check.is_some() || self.update_download.is_some();
                    if ui
                        .add_enabled_ui(!update_busy, |ui| {
                            secondary_action(ui, "Check for updates")
                        })
                        .inner
                        .clicked()
                    {
                        self.check_for_updates(ui.ctx());
                    }
                    let mut install_update = false;
                    if let Some(release) = self.update_release.as_ref() {
                        if release.installer_url.is_some() && release.installer_sha256.is_some() {
                            install_update = ui
                                .add_enabled_ui(!update_busy, |ui| {
                                    primary_action(ui, "Download and install")
                                })
                                .inner
                                .clicked();
                        }
                        if let Some(url) = release.release_url.as_deref() {
                            ui.hyperlink_to("View release on GitHub", url);
                        }
                    }
                    if install_update {
                        self.install_update(ui.ctx());
                    }
                });
                ui.add_space(14.0);
                section(ui, "Core components");
                status_row(ui, "ADB (Android Debug Bridge)", &self.adb_status);
                let server =
                    if idcam_streaming::adb_runtime::AdbRuntime::locate_scrcpy_server().is_ok() {
                        "Bundled scrcpy server v5.0.1"
                    } else {
                        "scrcpy server file not found"
                    };
                status_row(ui, "scrcpy camera server", server);
                status_row(ui, "FFmpeg", &self.ffmpeg);
                gap_rule(ui);
                section(ui, "Third-party components");
                for (name, license) in [
                    ("Rust and standard library", "MIT / Apache-2.0"),
                    ("egui / eframe", "MIT / Apache-2.0"),
                    ("serde", "MIT / Apache-2.0"),
                    ("scrcpy-server (Genymobile)", "Apache-2.0"),
                    (
                        "FFmpeg (separate process)",
                        "LGPL/GPL depending on the build",
                    ),
                ] {
                    ui.horizontal(|ui| {
                        ui.label(name);
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            note(ui, license)
                        });
                    });
                }
                ui.add_space(16.0);
                section(ui, "User data");
                if let Some(path) = Self::settings_path() {
                    note(ui, &path.display().to_string());
                }
            }
        }
    }

    fn apply_settings_draft(&mut self) {
        let capture_changed = self.preferences.default_resolution
            != self.settings_draft.default_resolution
            || self.preferences.default_frame_rate != self.settings_draft.default_frame_rate
            // The selected aspect is part of the scrcpy camera capture request.
            // Restart an active session so Android negotiates a new capture size,
            // matching the original IDCam behavior instead of only cropping the
            // currently negotiated stream in the desktop preview.
            || self.preferences.preview_aspect != self.settings_draft.preview_aspect
            || self.preferences.allow_aspect_crop_fallback
                != self.settings_draft.allow_aspect_crop_fallback;
        self.preferences = self.settings_draft.clone();
        self.transform.aspect = self.preferences.preview_aspect;
        self.grid = self.preferences.show_composition_grid;
        self.show_info = self.preferences.show_stream_info;
        self.show_connection = self.preferences.show_connection_indicator;
        self.filters = self.preferences.filters;
        self.facing = self.preferences.default_camera;
        self.transform.rotation = self.preferences.rotation as u16;
        self.transform.mirror = self.preferences.mirror_image;
        if let Some(session) = &self.session {
            session
                .camera_enabled
                .store(self.preferences.virtual_camera_enabled, Ordering::Release);
        }
        match self.save_settings() {
            Ok(()) => {
                self.status = "Settings saved".into();
                if capture_changed {
                    self.restart_stream_for_quality();
                }
                super::logging::set_verbosity(self.preferences.log_verbosity);
                self.settings_open = false;
            }
            Err(error) => self.status = format!("Settings: {error}"),
        }
    }
}
