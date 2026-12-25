#![cfg_attr(target_os = "windows", windows_subsystem = "windows")]

use eframe::egui;
use idcam_core::composition::FrameComposer;
use idcam_core::settings::{AppSettings, CameraFacing, FilterSettings};
use idcam_streaming::adb::{AdbDevice, DeviceState};
use idcam_streaming::adb_runtime::AdbRuntime;
use idcam_streaming::pipeline::ProcessingSettings;
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::mpsc::{self, Receiver, TryRecvError};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

mod camera_controls;
mod logging;
mod preview_texture;
mod session;
mod settings_ui;
mod ui;
mod updater;
use session::{CameraStartOptions, Session, Transform};

#[derive(Clone, Copy)]
enum WifiAction {
    Pair,
    Connect,
    Disconnect,
}

struct Desktop {
    ffmpeg: String,
    filters: FilterSettings,
    filters_enabled: bool,
    zoom: f64,
    session: Option<Session>,
    camera_start: Option<CameraStartJob>,
    restart_pending: bool,
    texture: Option<egui::TextureHandle>,
    preview_gpu: Option<preview_texture::PreviewGpu>,
    preview_view: Option<(egui::TextureId, [usize; 2])>,
    gpu_preview_failed: bool,
    preview_upload: idcam_streaming::metrics::LatencyWindow,
    status: String,
    transform: Transform,
    composer: Option<((usize, usize), FrameComposer)>,
    icon: Option<egui::TextureHandle>,
    settings_open: bool,
    settings_tab: ui::SettingsTab,
    facing: CameraFacing,
    grid: bool,
    show_info: bool,
    show_connection: bool,
    preferences: AppSettings,
    settings_draft: AppSettings,
    settings_position: Option<egui::Pos2>,
    last_metrics: std::time::Instant,
    last_decoder_end: Option<idcam_streaming::decoder::ReaderEnd>,
    adb_status: String,
    adb_has_result: bool,
    adb_devices: Vec<AdbDevice>,
    detached_devices: HashSet<String>,
    adb_scan: Option<Receiver<std::io::Result<Vec<AdbDevice>>>>,
    adb_next_scan: Instant,
    wifi_host: String,
    wifi_pair_port: String,
    wifi_connect_port: String,
    wifi_pair_code: String,
    wifi_status: String,
    wifi_action: Option<WifiActionJob>,
    update_check_started: bool,
    update_check: Option<Receiver<Result<Option<updater::ReleaseInfo>, String>>>,
    update_download: Option<Receiver<Result<PathBuf, String>>>,
    update_release: Option<updater::ReleaseInfo>,
    update_status: String,
}

struct CameraStartJob {
    receiver: Receiver<Result<Session, String>>,
    cancel: Arc<AtomicBool>,
}

struct WifiActionJob {
    receiver: Receiver<Result<String, String>>,
    cancel: Arc<AtomicBool>,
}

impl Drop for WifiActionJob {
    fn drop(&mut self) {
        self.cancel
            .store(true, std::sync::atomic::Ordering::Release);
    }
}

impl Drop for CameraStartJob {
    fn drop(&mut self) {
        // Closing the window or replacing the job must request cancellation too.
        // Startup checks this flag between bounded ADB/scrcpy operations.
        self.cancel
            .store(true, std::sync::atomic::Ordering::Release);
    }
}

impl Default for Desktop {
    fn default() -> Self {
        Self {
            ffmpeg: bundled_ffmpeg(),
            filters: FilterSettings::default(),
            filters_enabled: false,
            zoom: 1.0,
            session: None,
            camera_start: None,
            restart_pending: false,
            texture: None,
            preview_gpu: None,
            preview_view: None,
            gpu_preview_failed: false,
            preview_upload: Default::default(),
            status: "Ready".into(),
            transform: Transform::default(),
            composer: None,
            icon: None,
            settings_open: false,
            settings_tab: ui::SettingsTab::Streaming,
            facing: CameraFacing::Back,
            grid: false,
            show_info: true,
            show_connection: true,
            preferences: AppSettings::default(),
            settings_draft: AppSettings::default(),
            settings_position: None,
            last_metrics: std::time::Instant::now(),
            last_decoder_end: None,
            adb_status: "Not checked in this session".into(),
            adb_has_result: false,
            adb_devices: Vec::new(),
            detached_devices: HashSet::new(),
            adb_scan: None,
            adb_next_scan: Instant::now(),
            wifi_host: String::new(),
            wifi_pair_port: String::new(),
            wifi_connect_port: String::new(),
            wifi_pair_code: String::new(),
            wifi_status: "Not connected".into(),
            wifi_action: None,
            update_check_started: false,
            update_check: None,
            update_download: None,
            update_release: None,
            update_status: "Update check has not run yet.".into(),
        }
    }
}

fn bundled_ffmpeg() -> String {
    let executable = if cfg!(windows) {
        "ffmpeg.exe"
    } else {
        "ffmpeg"
    };
    if let Ok(current) = std::env::current_exe() {
        for root in current.ancestors() {
            let candidate = root.join("tools").join("ffmpeg").join(executable);
            if candidate.is_file() {
                return candidate.to_string_lossy().into_owned();
            }
        }
    }
    executable.into()
}

impl Desktop {
    pub(crate) fn check_for_updates(&mut self, ctx: &egui::Context) {
        if self.update_check.is_some() || self.update_download.is_some() {
            return;
        }
        self.update_release = None;
        self.update_status = "Checking GitHub for the latest IDCam Rust release…".into();
        let (sender, receiver) = mpsc::channel();
        self.update_check = Some(receiver);
        let repaint = ctx.clone();
        thread::spawn(move || {
            let result = updater::check_latest(env!("CARGO_PKG_VERSION"));
            let _ = sender.send(result);
            repaint.request_repaint();
        });
    }

    pub(crate) fn install_update(&mut self, ctx: &egui::Context) {
        if self.update_download.is_some() {
            return;
        }
        let Some(release) = self.update_release.clone() else {
            return;
        };
        if release.installer_url.is_none() || release.installer_sha256.is_none() {
            self.update_status =
                "This release does not have a verifiable Windows installer.".into();
            return;
        }
        self.update_status = format!("Downloading IDCam {}…", release.tag_name);
        let (sender, receiver) = mpsc::channel();
        self.update_download = Some(receiver);
        let repaint = ctx.clone();
        thread::spawn(move || {
            let result = updater::download_and_verify(&release);
            let _ = sender.send(result);
            repaint.request_repaint();
        });
    }

    pub(crate) fn poll_update(&mut self, ctx: &egui::Context) {
        if let Some(receiver) = self.update_check.take() {
            match receiver.try_recv() {
                Ok(result) => match result {
                    Ok(Some(release)) => {
                        self.update_status = format!("Version {} is available.", release.tag_name);
                        self.update_release = Some(release);
                    }
                    Ok(None) => {
                        self.update_status = "IDCam is up to date.".into();
                        self.update_release = None;
                    }
                    Err(error) => {
                        self.update_status = format!("Could not check for updates: {error}");
                        self.update_release = None;
                    }
                },
                Err(TryRecvError::Disconnected) => {
                    self.update_status = "Update check stopped unexpectedly.".into();
                }
                Err(TryRecvError::Empty) => self.update_check = Some(receiver),
            }
        }

        if let Some(receiver) = self.update_download.take() {
            match receiver.try_recv() {
                Ok(result) => match result {
                    Ok(path) => match std::process::Command::new(&path).spawn() {
                        Ok(_) => {
                            self.update_status = "Installer launched. IDCam is closing…".into();
                            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
                        }
                        Err(error) => {
                            self.update_status = format!("Could not start installer: {error}");
                        }
                    },
                    Err(error) => {
                        self.update_status = format!("Update download failed: {error}");
                    }
                },
                Err(TryRecvError::Disconnected) => {
                    self.update_status = "Update download stopped unexpectedly.".into();
                }
                Err(TryRecvError::Empty) => self.update_download = Some(receiver),
            }
        }
    }

    fn restart_stream_for_quality(&mut self) {
        if let Some(job) = &self.camera_start {
            self.restart_pending = true;
            job.cancel.store(true, std::sync::atomic::Ordering::Release);
            self.status = "Applying streaming quality…".into();
        } else if self.session.is_some() {
            self.session = None;
            self.clear_preview();
            if let Err(error) = self.start() {
                self.status = format!("Camera failed to start: {error}");
            }
        }
    }
    fn clear_preview(&mut self) {
        self.texture = None;
        self.preview_view = None;
        // Keep the registered GPU texture for reuse after a camera restart.
    }
    fn start_adb_scan(&mut self) {
        if self.adb_scan.is_some() {
            return;
        }
        let (sender, receiver) = mpsc::channel();
        self.adb_scan = Some(receiver);
        self.adb_next_scan = Instant::now() + Duration::from_secs(3);
        // Keep the last known connection state visible while periodic ADB
        // refreshes run. Show a loading state only for the initial scan.
        if !self.adb_has_result {
            self.adb_status = "Checking ADB and connected devices…".into();
        }
        thread::spawn(move || {
            let result = AdbRuntime::locate().and_then(|adb| adb.list_devices());
            let _ = sender.send(result);
        });
    }

    fn poll_adb_scan(&mut self) {
        let result = match self.adb_scan.as_ref().map(Receiver::try_recv) {
            Some(Ok(result)) => Some(result),
            Some(Err(TryRecvError::Disconnected)) => Some(Err(std::io::Error::other(
                "ADB discovery worker stopped unexpectedly",
            ))),
            Some(Err(TryRecvError::Empty)) | None => None,
        };
        if let Some(result) = result {
            self.adb_scan = None;
            self.adb_next_scan = Instant::now() + Duration::from_secs(3);
            self.adb_has_result = true;
            match result {
                Ok(devices) => {
                    let count = devices
                        .iter()
                        .filter(|device| device.state == DeviceState::Device)
                        .count();
                    self.adb_status = if count == 0 {
                        "No ready Android device detected".into()
                    } else {
                        format!("ADB ready · {count} device(s) detected")
                    };
                    self.adb_devices = devices;
                }
                Err(error) => {
                    self.adb_status = if error.kind() == std::io::ErrorKind::NotFound {
                        "ADB was not found".into()
                    } else if error.kind() == std::io::ErrorKind::TimedOut {
                        "ADB did not respond within 8 seconds".into()
                    } else {
                        format!("ADB discovery failed: {error}")
                    };
                    self.adb_devices.clear();
                }
            }
        }
        if self.adb_scan.is_none() && Instant::now() >= self.adb_next_scan {
            self.start_adb_scan();
        }
    }

    fn start_wifi_action(&mut self, action: WifiAction) {
        if self.wifi_action.is_some() {
            return;
        }
        let host = self.wifi_host.trim().to_owned();
        let port = match action {
            WifiAction::Pair => &self.wifi_pair_port,
            _ => &self.wifi_connect_port,
        }
        .trim()
        .parse::<u16>();
        let Ok(port) = port else {
            self.wifi_status = "Enter a valid port.".into();
            return;
        };
        let code = self.wifi_pair_code.clone();
        let (tx, rx) = mpsc::channel();
        let cancel = Arc::new(AtomicBool::new(false));
        let worker_cancel = cancel.clone();
        self.wifi_action = Some(WifiActionJob {
            receiver: rx,
            cancel,
        });
        self.wifi_status = match action {
            WifiAction::Pair => "Pairing…",
            WifiAction::Connect => "Connecting…",
            WifiAction::Disconnect => "Disconnecting…",
        }
        .into();
        thread::spawn(move || {
            let result = AdbRuntime::locate()
                .and_then(|adb| match action {
                    WifiAction::Pair => adb
                        .pair_wifi_with_cancel(&host, port, &code, &worker_cancel)
                        .map(|_| {
                            "Paired. Enter the wireless debugging connection port, then connect."
                                .into()
                        }),
                    WifiAction::Connect => adb
                        .connect_wifi_with_cancel(&host, port, &worker_cancel)
                        .map(|_| "Connected over Wi-Fi.".into()),
                    WifiAction::Disconnect => adb
                        .disconnect_wifi_with_cancel(&host, port, &worker_cancel)
                        .map(|_| "Disconnected.".into()),
                })
                .map_err(|error| error.to_string());
            let _ = tx.send(result);
        });
    }

    fn poll_wifi_action(&mut self) {
        let result = match self.wifi_action.as_ref().map(|job| job.receiver.try_recv()) {
            Some(Ok(result)) => Some(result),
            Some(Err(TryRecvError::Disconnected)) => {
                Some(Err("ADB action stopped unexpectedly.".into()))
            }
            _ => None,
        };
        if let Some(result) = result {
            self.wifi_action = None;
            self.wifi_status = match result {
                Ok(message) => message,
                Err(error) => error,
            };
            self.adb_next_scan = Instant::now();
        }
    }

    fn settings_path() -> Option<PathBuf> {
        std::env::var_os("LOCALAPPDATA")
            .map(|root| PathBuf::from(root).join("IDCam-Rust").join("settings.json"))
    }

    fn load_settings(&mut self) {
        let Some(path) = Self::settings_path() else {
            return;
        };
        let Ok(bytes) = std::fs::read(path) else {
            return;
        };
        match serde_json::from_slice::<AppSettings>(&bytes) {
            Ok(settings) => {
                let (settings, _) = settings.validate();
                self.filters = settings.filters;
                self.transform.rotation = settings.rotation as u16;
                self.transform.mirror = settings.mirror_image;
                self.transform.aspect = settings.preview_aspect;
                self.facing = settings.default_camera;
                self.grid = settings.show_composition_grid;
                self.show_info = settings.show_stream_info;
                self.show_connection = settings.show_connection_indicator;
                self.preferences = settings;
                logging::set_verbosity(self.preferences.log_verbosity);
            }
            Err(error) => self.status = format!("Settings: {error}"),
        }
    }

    fn save_settings(&mut self) -> Result<(), Box<dyn std::error::Error>> {
        let path = Self::settings_path().ok_or("LOCALAPPDATA unavailable")?;
        std::fs::create_dir_all(path.parent().ok_or("invalid settings path")?)?;
        let settings = AppSettings {
            filters: self.filters,
            rotation: self.transform.rotation as i32,
            mirror_image: self.transform.mirror,
            preview_aspect: self.transform.aspect,
            default_camera: self.facing,
            show_composition_grid: self.grid,
            show_stream_info: self.show_info,
            show_connection_indicator: self.show_connection,
            ..self.preferences.clone()
        };
        std::fs::write(path, serde_json::to_vec_pretty(&settings)?)?;
        Ok(())
    }

    fn start(&mut self) -> std::io::Result<()> {
        let device = self
            .adb_devices
            .iter()
            .find(|device| {
                device.state == DeviceState::Device
                    && !self.detached_devices.contains(&device.serial)
            })
            .ok_or_else(|| {
                std::io::Error::new(
                    std::io::ErrorKind::NotConnected,
                    "No authorized Android phone is connected through ADB.",
                )
            })?;
        let ffmpeg = PathBuf::from(&self.ffmpeg);
        let serial = device.serial.clone();
        let facing = self.facing;
        let resolution = self.preferences.default_resolution;
        let fps = self.preferences.default_frame_rate.max(1) as u32;
        let aspect = self.transform.aspect;
        let generation = self.last_metrics.elapsed().as_nanos() as u64;
        let cancel = Arc::new(AtomicBool::new(false));
        let worker_cancel = cancel.clone();
        let (sender, receiver) = mpsc::channel();
        self.status =
            "Starting camera… connecting to the phone and starting the video stream".into();
        thread::Builder::new()
            .name("idcam-camera-start".into())
            .spawn(move || {
                let result = Session::start_camera_with_cancel(CameraStartOptions {
                    ffmpeg: Path::new(&ffmpeg),
                    serial: &serial,
                    facing,
                    resolution,
                    fps,
                    aspect,
                    generation,
                    cancel: Some(&worker_cancel),
                })
                .map_err(|error| error.to_string());
                let _ = sender.send(result);
            })?;
        self.camera_start = Some(CameraStartJob { receiver, cancel });
        Ok(())
    }

    fn poll_camera_start(&mut self) {
        let result = match self
            .camera_start
            .as_ref()
            .map(|job| job.receiver.try_recv())
        {
            Some(Ok(result)) => Some(result),
            Some(Err(TryRecvError::Disconnected)) => {
                Some(Err("Camera startup worker stopped unexpectedly.".into()))
            }
            Some(Err(TryRecvError::Empty)) | None => None,
        };
        if let Some(result) = result {
            self.camera_start = None;
            if std::mem::take(&mut self.restart_pending) {
                // Release any session that completed concurrently with cancellation.
                drop(result);
                self.clear_preview();
                if let Err(error) = self.start() {
                    self.status = format!("Camera failed to start: {error}");
                }
                return;
            }
            match result {
                Ok(session) => {
                    session.camera_enabled.store(
                        self.preferences.virtual_camera_enabled,
                        std::sync::atomic::Ordering::Release,
                    );
                    self.session = Some(session);
                    self.clear_preview();
                    self.last_metrics = Instant::now();
                    self.last_decoder_end = None;
                    tracing::info!("Android camera stream started");
                    self.status = "Streaming Android camera".into();
                }
                Err(error) => {
                    if error.contains("canceled") {
                        self.status = "Camera start canceled".into();
                    } else {
                        tracing::warn!(error = %error, "Android camera stream failed to start");
                        self.status = format!("Camera failed to start: {error}");
                    }
                }
            }
        }
    }

    fn update_frame(&mut self, ctx: &egui::Context, render: &mut eframe::Frame) {
        let Some(session) = self.session.as_ref() else {
            return;
        };
        session.set_preview_wakeup(ctx);
        if let Some(end) = session.decoder_end() {
            session
                .camera_enabled
                .store(false, std::sync::atomic::Ordering::Release);
            self.clear_preview();
            self.status = format!("Camera stream ended: {end:?}. Turn camera off to restart.");
            if self.last_decoder_end != Some(end) {
                tracing::info!(?end, "Decoder finished");
                self.last_decoder_end = Some(end);
            }
            return;
        }
        session.pipeline.set_settings(ProcessingSettings {
            filters: self.filters,
            filters_enabled: self.filters_enabled,
            zoom: self.zoom,
        });
        *session.transform.lock().unwrap_or_else(|e| e.into_inner()) = self.transform;
        if let Some(frame) = session.fanout.take_preview(Duration::ZERO) {
            let (w, h) = frame.dimensions();
            let target = self.transform.size(w, h);
            let identity =
                target == (w, h) && self.transform.rotation == 0 && !self.transform.mirror;
            if !identity && self.composer.as_ref().map(|c| c.0) != Some(target) {
                self.composer = FrameComposer::new(target.0, target.1, true)
                    .ok()
                    .map(|c| (target, c));
            }
            let image = if identity {
                Some(frame.pixels())
            } else {
                self.composer.as_mut().and_then(|(_, c)| {
                    c.compose(
                        frame.pixels(),
                        w,
                        h,
                        self.transform.rotation,
                        self.transform.mirror,
                    )
                    .ok()
                })
            };
            let Some(image) = image else {
                return;
            };
            let upload_started = Instant::now();
            let gpu_id = if self.gpu_preview_failed {
                None
            } else {
                match preview_texture::upload(
                    &mut self.preview_gpu,
                    render,
                    [target.0, target.1],
                    image,
                ) {
                    Ok(id) => Some(id),
                    Err(error) => {
                        tracing::warn!(%error, "Using CPU preview texture fallback");
                        self.gpu_preview_failed = true;
                        None
                    }
                }
            };
            if let Some(id) = gpu_id {
                self.preview_view = Some((id, [target.0, target.1]));
            } else {
                let pixels = image
                    .as_chunks::<4>()
                    .0
                    .iter()
                    .map(|p| egui::Color32::from_rgba_unmultiplied(p[2], p[1], p[0], p[3]))
                    .collect();
                let image = egui::ColorImage::new([target.0, target.1], pixels);
                if let Some(texture) = self.texture.as_mut() {
                    texture.set(image, egui::TextureOptions::LINEAR);
                } else {
                    self.texture =
                        Some(ctx.load_texture("preview", image, egui::TextureOptions::LINEAR));
                }
                self.preview_view = self
                    .texture
                    .as_ref()
                    .map(|texture| (texture.id(), [target.0, target.1]));
            }
            self.preview_upload.record(upload_started.elapsed());
            session.preview_age.record(frame.received.elapsed());
        }
        if self.last_metrics.elapsed() >= Duration::from_secs(5) {
            use std::sync::atomic::Ordering;
            let metrics = session.pipeline.metrics();
            let preview = session.preview_age.summary();
            let upload = self.preview_upload.summary();
            let vcam_age = session.virtual_camera_age.summary();
            let vcam_write = session.virtual_camera_write.summary();
            let (preview_stale, vcam_stale) = session.fanout.stale_counts();
            tracing::info!(
                processed = metrics.processed.load(Ordering::Relaxed),
                dropped = metrics.dropped.load(Ordering::Relaxed),
                pipeline_stale = metrics.stale.load(Ordering::Relaxed),
                preview_stale,
                vcam_stale,
                failures = metrics.failures.load(Ordering::Relaxed),
                replaced = session.pipeline.input_replaced(),
                preview_age_p50_us = preview.p50_us,
                preview_age_p95_us = preview.p95_us,
                preview_age_p99_us = preview.p99_us,
                preview_upload_p50_us = upload.p50_us,
                preview_upload_p95_us = upload.p95_us,
                preview_upload_p99_us = upload.p99_us,
                vcam_age_p50_us = vcam_age.p50_us,
                vcam_age_p95_us = vcam_age.p95_us,
                vcam_age_p99_us = vcam_age.p99_us,
                vcam_write_p50_us = vcam_write.p50_us,
                vcam_write_p95_us = vcam_write.p95_us,
                vcam_write_p99_us = vcam_write.p99_us,
                "Pipeline counters"
            );
            self.last_metrics = std::time::Instant::now();
        }
    }
}

fn main() -> eframe::Result {
    let _log_guard = Desktop::settings_path()
        .and_then(|path| path.parent().map(|dir| dir.join("logs")))
        .and_then(|dir| logging::initialize(&dir));
    tracing::info!("IDCam Rust starting");
    let (rgba, width, height) = ui::icon_rgba();
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1180.0, 672.0])
            .with_min_inner_size([1000.0, 660.0])
            .with_icon(std::sync::Arc::new(egui::IconData {
                rgba,
                width,
                height,
            })),
        ..Default::default()
    };
    eframe::run_native(
        "IDCam",
        options,
        Box::new(|cc| {
            let mut desktop = Desktop::default();
            ui::initialize(&cc.egui_ctx, &mut desktop);
            desktop.load_settings();
            Ok(Box::new(desktop))
        }),
    )
}

#[cfg(test)]
mod lifecycle_tests {
    use super::*;

    #[test]
    fn dropping_camera_start_job_requests_cancellation() {
        let (sender, receiver) = mpsc::channel();
        let cancel = Arc::new(AtomicBool::new(false));
        let job = CameraStartJob {
            receiver,
            cancel: cancel.clone(),
        };
        drop(sender);
        drop(job);
        assert!(cancel.load(std::sync::atomic::Ordering::Acquire));
    }

    #[test]
    fn dropping_wifi_action_requests_cancellation() {
        let (sender, receiver) = mpsc::channel();
        let cancel = Arc::new(AtomicBool::new(false));
        let job = WifiActionJob {
            receiver,
            cancel: cancel.clone(),
        };
        drop(sender);
        drop(job);
        assert!(cancel.load(std::sync::atomic::Ordering::Acquire));
    }

    #[test]
    fn pre_canceled_start_exits_before_looking_for_adb() {
        let cancel = AtomicBool::new(true);
        let result = Session::start_camera_with_cancel(CameraStartOptions {
            ffmpeg: Path::new("missing-ffmpeg.exe"),
            serial: "not-a-device",
            facing: CameraFacing::Back,
            resolution: idcam_core::settings::StreamResolution::P1080,
            fps: 30,
            aspect: idcam_core::settings::PreviewAspect::Ratio16x9,
            generation: 1,
            cancel: Some(&cancel),
        });
        let error = match result {
            Err(error) => error,
            Ok(_) => panic!("a pre-canceled start must not continue"),
        };
        assert_eq!(error.kind(), std::io::ErrorKind::Interrupted);
        assert_eq!(error.to_string(), "camera start canceled");
    }
}
