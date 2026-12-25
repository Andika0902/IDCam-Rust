use crate::camera_controls::{self, CameraControls, SharedControls};
use idcam_core::settings::{full_size, CameraFacing, PreviewAspect};
use idcam_streaming::adb_runtime::AdbRuntime;
use idcam_streaming::decoder::FfmpegDecoder;
use idcam_streaming::fanout::FrameFanOut;
use idcam_streaming::pipeline::FramePipeline;
use idcam_streaming::scrcpy::{build_arguments, CameraStreamRequest, DEVICE_SERVER_PATH};
use std::io;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::path::Path;
use std::process::Child;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::Duration;

pub struct Session {
    pub pipeline: FramePipeline,
    pub fanout: Arc<FrameFanOut>,
    pub camera_enabled: Arc<AtomicBool>,
    pub camera_status: Arc<Mutex<String>>,
    pub preview_age: Arc<idcam_streaming::metrics::LatencyWindow>,
    pub virtual_camera_age: Arc<idcam_streaming::metrics::LatencyWindow>,
    pub virtual_camera_write: Arc<idcam_streaming::metrics::LatencyWindow>,
    pub transform: Arc<Mutex<Transform>>,
    decoder: FfmpegDecoder,
    running: Arc<AtomicBool>,
    workers: Vec<JoinHandle<()>>,
    feeder: Option<JoinHandle<io::Result<u64>>>,
    adb: Option<AdbRuntime>,
    server: Option<Child>,
    serial: Option<String>,
    forward_port: Option<u16>,
    pub camera_controls: SharedControls,
    preview_wakeup: Arc<OnceLock<eframe::egui::Context>>,
}

pub struct CameraStartOptions<'a> {
    pub ffmpeg: &'a Path,
    pub serial: &'a str,
    pub facing: CameraFacing,
    pub resolution: idcam_core::settings::StreamResolution,
    pub fps: u32,
    pub aspect: PreviewAspect,
    pub generation: u64,
    pub cancel: Option<&'a AtomicBool>,
}

struct ServerGuard(Option<Child>);
impl Drop for ServerGuard {
    fn drop(&mut self) {
        if let Some(child) = self.0.as_mut() {
            let _ = child.kill();
            let _ = child.wait();
        }
    }
}

struct ForwardGuard {
    adb: AdbRuntime,
    serial: String,
    port: u16,
    active: bool,
}
impl Drop for ForwardGuard {
    fn drop(&mut self) {
        if self.active {
            let port = format!("tcp:{}", self.port);
            let _ = self
                .adb
                .command_text(&["-s", &self.serial, "forward", "--remove", &port]);
        }
    }
}

#[derive(Clone, Copy, Default)]
pub struct Transform {
    pub rotation: u16,
    pub mirror: bool,
    pub aspect: PreviewAspect,
}

impl Transform {
    pub fn size(self, width: usize, height: usize) -> (usize, usize) {
        if let Some(ratio) = self.aspect.ratio() {
            full_size(height, ratio).unwrap_or((width & !1, height & !1))
        } else if self.rotation == 90 || self.rotation == 270 {
            (height & !1, width & !1)
        } else {
            (width & !1, height & !1)
        }
    }
}

impl Session {
    pub fn start_camera_with_cancel(options: CameraStartOptions<'_>) -> io::Result<Self> {
        let CameraStartOptions {
            ffmpeg,
            serial,
            facing,
            resolution,
            fps,
            aspect,
            generation,
            cancel,
        } = options;
        check_start_cancelled(cancel)?;
        let adb = AdbRuntime::locate()?;
        check_start_cancelled(cancel)?;
        let local_server = AdbRuntime::locate_scrcpy_server()?;
        if let Some(cancel) = cancel {
            adb.push_server_with_cancel(serial, &local_server, DEVICE_SERVER_PATH, cancel)?;
        } else {
            adb.push_server(serial, &local_server, DEVICE_SERVER_PATH)?;
        }
        check_start_cancelled(cancel)?;
        let cameras = match cancel {
            Some(cancel) => adb.list_cameras_with_cancel(serial, DEVICE_SERVER_PATH, cancel)?,
            None => adb.list_cameras(serial, DEVICE_SERVER_PATH)?,
        };
        check_start_cancelled(cancel)?;
        let wanted = if facing == CameraFacing::Back {
            "back"
        } else {
            "front"
        };
        let selected = idcam_streaming::adb::parse_cameras(&cameras)
            .into_iter()
            .find(|camera| camera.facing == wanted);
        if selected.is_none() {
            return Err(io::Error::new(
                io::ErrorKind::NotFound,
                format!("The Android device did not report a {wanted} camera via scrcpy."),
            ));
        }
        let request = CameraStreamRequest {
            serial: serial.to_owned(),
            camera: facing,
            resolution,
            frame_rate: fps,
            aspect,
            display_size: None,
        };
        // scrcpy parses the hexadecimal ID as a signed Java int.
        let scid = ((std::process::id() ^ generation as u32 ^ 0x51ca_0001) & 0x7fff_ffff).max(1);
        let server_args = build_arguments(&request, scid)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidInput, e))?;
        let socket_name = format!("scrcpy_{scid:08x}");
        let local_abstract = format!("localabstract:{socket_name}");
        let forward_args = ["-s", serial, "forward", "tcp:0", &local_abstract];
        let (ok, stdout, stderr) = match cancel {
            Some(cancel) => adb.command_text_with_cancel(&forward_args, cancel)?,
            None => adb.command_text(&forward_args)?,
        };
        if !ok {
            return Err(io::Error::other(format!("adb forward failed: {stderr}")));
        }
        let port: u16 = stdout
            .trim()
            .parse()
            .map_err(|_| io::Error::other("adb returned an invalid forwarded port"))?;
        let mut forward = ForwardGuard {
            adb: adb.clone(),
            serial: serial.to_owned(),
            port,
            active: true,
        };
        check_start_cancelled(cancel)?;
        let mut args = vec![
            "-s".to_owned(),
            serial.to_owned(),
            "shell".into(),
            format!("CLASSPATH={DEVICE_SERVER_PATH}"),
            "app_process".into(),
            "/".into(),
            "com.genymobile.scrcpy.Server".into(),
            "5.0.1".into(),
        ];
        args.extend(server_args);
        let refs: Vec<&str> = args.iter().map(String::as_str).collect();
        let mut server = ServerGuard(Some(adb.start_server(&refs)?));
        check_start_cancelled(cancel)?;
        let address = SocketAddr::from(([127, 0, 0, 1], port));
        let deadline = std::time::Instant::now() + Duration::from_secs(12);
        let (mut video, first, first_len) = loop {
            check_start_cancelled(cancel)?;
            if let Some(status) = server.0.as_mut().expect("server guard").try_wait()? {
                return Err(io::Error::other(format!(
                    "scrcpy server exited before video started: {status}"
                )));
            }
            match TcpStream::connect_timeout(&address, Duration::from_millis(350)) {
                Ok(mut stream) => {
                    stream.set_nodelay(true)?;
                    stream.set_read_timeout(Some(Duration::from_millis(350)))?;
                    let mut first = [0u8; 64 * 1024];
                    match stream.read(&mut first) {
                        Ok(n) if n > 0 => break (stream, first, n),
                        Ok(_) => {}
                        Err(error)
                            if matches!(
                                error.kind(),
                                io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
                            ) => {}
                        Err(error) => return Err(error),
                    }
                }
                Err(_) if std::time::Instant::now() < deadline => {
                    thread::sleep(Duration::from_millis(100));
                }
                Err(error) => {
                    return Err(io::Error::new(
                        error.kind(),
                        format!("cannot connect to scrcpy video socket: {error}"),
                    ));
                }
            }
            if std::time::Instant::now() >= deadline {
                return Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "scrcpy did not accept the video socket handshake",
                ));
            }
            thread::sleep(Duration::from_millis(100));
        };
        video.set_nodelay(true)?;
        video.set_read_timeout(Some(Duration::from_millis(350)))?;
        let mut header = first[1..first_len].to_vec(); // scrcpy send_dummy_byte confirmation
        check_start_cancelled(cancel)?;
        let control = TcpStream::connect_timeout(&address, Duration::from_secs(2))?;
        control.set_nodelay(true)?;
        let deadline = std::time::Instant::now() + Duration::from_secs(8);
        let dimensions = loop {
            check_start_cancelled(cancel)?;
            if let Some(size) = idcam_streaming::h264::find_dimensions(&header) {
                break size;
            }
            if header.len() > 2 * 1024 * 1024 || std::time::Instant::now() >= deadline {
                return Err(io::Error::other("scrcpy did not provide a valid H.264 SPS"));
            }
            let mut buffer = [0u8; 64 * 1024];
            let n = match video.read(&mut buffer) {
                Ok(n) => n,
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
                    ) =>
                {
                    continue;
                }
                Err(error) => return Err(error),
            };
            if n == 0 {
                return Err(io::Error::new(
                    io::ErrorKind::UnexpectedEof,
                    "scrcpy video socket closed before SPS",
                ));
            }
            header.extend_from_slice(&buffer[..n]);
        };
        check_start_cancelled(cancel)?;
        let (w, h) = (dimensions.width, dimensions.height);
        // Pipeline and fan-out slots start at generation zero for each new Session.
        // The independent scrcpy scid above uses `generation`; frame slots must use their own generation.
        let mut decoder = FfmpegDecoder::start(ffmpeg, (w, h), (w, h), 0, 4)?;
        let mut pipe = decoder.take_input().expect("decoder input");
        pipe.write_all(&header)?;
        let feeder = thread::spawn(move || io::copy(&mut video, &mut pipe));
        let mut session = Self::assemble(
            decoder,
            feeder,
            fps,
            Some(adb),
            server.0.take(),
            Some(serial.to_owned()),
            Some(port),
        )?;
        let max_zoom = selected.and_then(|camera| camera.zoom_max);
        *session
            .camera_controls
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = CameraControls::new(max_zoom);
        session.workers.push(camera_controls::control_worker(
            control,
            session.camera_controls.clone(),
            session.running.clone(),
        )?);
        if let Some(server) = session.server.as_mut() {
            if let Some(stdout) = server.stdout.take() {
                session.workers.push(camera_controls::log_reader(
                    stdout,
                    session.camera_controls.clone(),
                ));
            }
            if let Some(stderr) = server.stderr.take() {
                session.workers.push(camera_controls::log_reader(
                    stderr,
                    session.camera_controls.clone(),
                ));
            }
        }
        forward.active = false;
        Ok(session)
    }

    fn assemble(
        decoder: FfmpegDecoder,
        feeder: JoinHandle<io::Result<u64>>,
        fps: u32,
        adb: Option<AdbRuntime>,
        server: Option<Child>,
        serial: Option<String>,
        forward_port: Option<u16>,
    ) -> io::Result<Self> {
        #[cfg(not(windows))]
        let _ = fps;
        let pipeline = FramePipeline::new();
        let fanout = Arc::new(FrameFanOut::default());
        let camera_enabled = Arc::new(AtomicBool::new(false));
        let camera_status = Arc::new(Mutex::new("Camera off".into()));
        let preview_age = Arc::new(idcam_streaming::metrics::LatencyWindow::default());
        let virtual_camera_age = Arc::new(idcam_streaming::metrics::LatencyWindow::default());
        let virtual_camera_write = Arc::new(idcam_streaming::metrics::LatencyWindow::default());
        let transform = Arc::new(Mutex::new(Transform::default()));
        let running = Arc::new(AtomicBool::new(true));
        let decoded = decoder.output();
        let input = pipeline.input_slot();
        let run = running.clone();
        let bridge = thread::spawn(move || {
            while run.load(Ordering::Acquire) {
                if let Some(frame) = decoded.take_timeout(Duration::from_millis(100)) {
                    let generation = frame.generation;
                    input.publish(generation, frame);
                } else if decoded.is_closed() {
                    break;
                }
            }
        });
        let processed = pipeline.output();
        let outputs = fanout.clone();
        let preview_wakeup = Arc::new(OnceLock::<eframe::egui::Context>::new());
        let wakeup = preview_wakeup.clone();
        let run = running.clone();
        let distributor = thread::spawn(move || {
            while run.load(Ordering::Acquire) {
                if let Some(frame) = processed.take_timeout(Duration::from_millis(100)) {
                    outputs.publish(frame);
                    if let Some(ctx) = wakeup.get() {
                        ctx.request_repaint();
                    }
                } else if processed.is_closed() {
                    break;
                }
            }
        });
        let mut workers = vec![bridge, distributor];
        #[cfg(windows)]
        {
            let camera = fanout.clone();
            let enabled = camera_enabled.clone();
            let status = camera_status.clone();
            let transforms = transform.clone();
            let ages = virtual_camera_age.clone();
            let write_times = virtual_camera_write.clone();
            let run = running.clone();
            workers.push(thread::spawn(move || {
                use idcam_core::composition::FrameComposer;
                use idcam_vcam::SharedFrameWriter;
                use std::time::Instant;
                let mut writer: Option<SharedFrameWriter> = None;
                let mut composer: Option<FrameComposer> = None;
                let mut dimensions = (0, 0);
                let mut retry = Instant::now();
                while run.load(Ordering::Acquire) {
                    let frame = camera.take_virtual_camera(Duration::from_millis(100));
                    if !enabled.load(Ordering::Acquire) {
                        writer = None;
                        *status.lock().unwrap_or_else(|e| e.into_inner()) = "Camera off".into();
                        continue;
                    }
                    let Some(frame) = frame else {
                        continue;
                    };
                    if writer.is_none() && Instant::now() >= retry {
                        match SharedFrameWriter::open(fps) {
                            Ok(w) => {
                                writer = Some(w);
                                *status.lock().unwrap_or_else(|e| e.into_inner()) =
                                    "Virtual camera writing".into();
                            }
                            Err(e) => {
                                *status.lock().unwrap_or_else(|e| e.into_inner()) =
                                    format!("Virtual camera: {e}");
                                retry = Instant::now() + Duration::from_secs(2);
                            }
                        }
                    }
                    let Some(w) = writer.as_mut() else {
                        continue;
                    };
                    let (width, height) = frame.dimensions();
                    let transform = *transforms.lock().unwrap_or_else(|e| e.into_inner());
                    let target = transform.size(width, height);
                    if dimensions != target {
                        composer = FrameComposer::new(target.0, target.1, true).ok();
                        dimensions = target;
                    }
                    let result = if target == (width, height)
                        && transform.rotation == 0
                        && !transform.mirror
                    {
                        Some(frame.pixels())
                    } else {
                        composer.as_mut().and_then(|c| {
                            c.compose(
                                frame.pixels(),
                                width,
                                height,
                                transform.rotation,
                                transform.mirror,
                            )
                            .ok()
                        })
                    };
                    if let Some(pixels) = result {
                        let write_start = Instant::now();
                        if let Err(e) = w.write(pixels, target.0, target.1) {
                            *status.lock().unwrap_or_else(|p| p.into_inner()) =
                                format!("Virtual camera: {e}");
                            writer = None;
                            retry = Instant::now() + Duration::from_secs(2);
                        } else {
                            write_times.record(write_start.elapsed());
                            ages.record(frame.received.elapsed());
                        }
                    }
                }
            }));
        }
        Ok(Self {
            pipeline,
            fanout,
            camera_enabled,
            camera_status,
            preview_age,
            virtual_camera_age,
            virtual_camera_write,
            transform,
            decoder,
            running,
            workers,
            feeder: Some(feeder),
            adb,
            server,
            serial,
            forward_port,
            camera_controls: Arc::new(Mutex::new(CameraControls::new(None))),
            preview_wakeup,
        })
    }

    pub fn set_preview_wakeup(&self, ctx: &eframe::egui::Context) {
        self.preview_wakeup.get_or_init(|| ctx.clone());
    }

    pub fn decoder_end(&self) -> Option<idcam_streaming::decoder::ReaderEnd> {
        self.decoder.reader_end()
    }
}

fn check_start_cancelled(cancel: Option<&AtomicBool>) -> io::Result<()> {
    if cancel.is_some_and(|flag| flag.load(Ordering::Acquire)) {
        Err(io::Error::new(
            io::ErrorKind::Interrupted,
            "camera start canceled",
        ))
    } else {
        Ok(())
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        self.running.store(false, Ordering::Release);
        self.decoder.stop();
        if let Some(server) = self.server.as_mut() {
            let _ = server.kill();
            let _ = server.wait();
        }
        if let (Some(adb), Some(serial), Some(port)) =
            (&self.adb, self.serial.as_deref(), self.forward_port)
        {
            let p = format!("tcp:{port}");
            let _ = adb.command_text(&["-s", serial, "forward", "--remove", &p]);
            let _ = adb.command_text(&["-s", serial, "shell", "rm", "-f", DEVICE_SERVER_PATH]);
        }
        self.pipeline.stop();
        self.fanout.close();
        for worker in self.workers.drain(..) {
            let _ = worker.join();
        }
        if let Some(feeder) = self.feeder.take() {
            let _ = feeder.join();
        }
    }
}

#[cfg(test)]
mod hardware_tests {
    use super::*;

    #[test]
    #[ignore = "requires an attached authorized Android device and FFmpeg"]
    fn starts_usb_camera_and_decodes_a_preview_frame() {
        let adb = AdbRuntime::locate().expect("locate ADB");
        let device = adb
            .list_devices()
            .expect("list ADB devices")
            .into_iter()
            .find(|device| device.state == idcam_streaming::adb::DeviceState::Device)
            .expect("authorized Android phone");
        let ffmpeg = std::env::var_os("IDCAM_TEST_FFMPEG").expect("set IDCAM_TEST_FFMPEG");
        let session = Session::start_camera_with_cancel(CameraStartOptions {
            ffmpeg: Path::new(&ffmpeg),
            serial: &device.serial,
            facing: CameraFacing::Back,
            resolution: idcam_core::settings::StreamResolution::P1080,
            fps: 30,
            aspect: PreviewAspect::Ratio16x9,
            // Exercise the high bit in the generated scrcpy session ID.
            generation: (std::process::id() ^ 0x51ca_0001 ^ 0x8000_0001) as u64,
            cancel: None,
        })
        .expect("start scrcpy camera stream");
        let frame = session
            .fanout
            .preview()
            .take_timeout(Duration::from_secs(20))
            .unwrap_or_else(|| {
                panic!(
                    "decoded preview frame; decoder_end={:?}, decoded={}, ffmpeg={:?}",
                    session.decoder_end(),
                    session
                        .decoder
                        .metrics()
                        .frames_read
                        .load(Ordering::Relaxed),
                    session.decoder.recent_errors()
                )
            });
        assert!(frame.dimensions().0 >= 640);
        assert!(frame.pixels().len() >= 640 * 360 * 4);
    }
}
