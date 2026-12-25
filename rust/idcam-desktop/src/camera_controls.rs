//! scrcpy camera control messages and confirmations for one live session.
use std::io::{self, BufRead, Read, Write};
use std::net::TcpStream;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

const STEP: f64 = 17.0 / 16.0;

#[derive(Debug)]
pub struct CameraControls {
    pub torch: bool,
    pub torch_requested: bool,
    pub native_zoom_index: i32,
    pub native_zoom_requested: i32,
    pub max_zoom_index: i32,
    pub status: Option<String>,
    pending_torch: Option<(bool, Instant)>,
}

impl CameraControls {
    pub fn new(max_zoom: Option<f64>) -> Self {
        let max_zoom_index = max_zoom
            .filter(|v| v.is_finite() && *v > 1.0)
            .map_or(0, |v| (v.ln() / STEP.ln() + 1e-9).floor() as i32)
            .clamp(0, 256);
        Self {
            torch: false,
            torch_requested: false,
            native_zoom_index: 0,
            native_zoom_requested: 0,
            max_zoom_index,
            status: None,
            pending_torch: None,
        }
    }

    pub fn ratio(index: i32) -> f64 {
        STEP.powi(index.max(0))
    }

    fn observe(&mut self, line: &str) {
        if let Some((_, value)) = line.split_once("Set camera zoom:") {
            if let Ok(ratio) = value.trim().parse::<f64>() {
                if ratio.is_finite() && ratio > 0.0 {
                    self.native_zoom_index = (ratio.ln() / STEP.ln()).round() as i32;
                    self.status = None;
                }
            }
        } else if line.contains("Turn camera torch on") {
            self.pending_torch = Some((true, Instant::now()));
            self.status = None;
        } else if line.contains("Turn camera torch off") {
            self.pending_torch = Some((false, Instant::now()));
            self.status = None;
        } else if line.contains("Camera error") {
            self.pending_torch = None;
            self.torch_requested = self.torch;
            self.native_zoom_requested = self.native_zoom_index;
            self.status = Some("The phone rejected a camera control command.".into());
        }
    }

    fn confirm_torch(&mut self) {
        if let Some((value, time)) = self.pending_torch {
            // scrcpy may log a Camera2 error shortly after the torch message.
            if time.elapsed() >= Duration::from_millis(300) {
                self.torch = value;
                self.pending_torch = None;
            }
        }
    }
}

pub type SharedControls = Arc<Mutex<CameraControls>>;

pub fn log_reader<R: Read + Send + 'static>(reader: R, state: SharedControls) -> JoinHandle<()> {
    thread::spawn(move || {
        for line in io::BufReader::new(reader).lines().map_while(Result::ok) {
            state
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .observe(&line);
        }
    })
}

pub fn control_worker(
    mut stream: TcpStream,
    state: SharedControls,
    running: Arc<AtomicBool>,
) -> io::Result<JoinHandle<()>> {
    stream.set_write_timeout(Some(Duration::from_millis(300)))?;
    Ok(thread::spawn(move || {
        let mut sent_torch = false;
        let mut sent_zoom = 0i32;
        let mut last_command = Instant::now();
        while running.load(Ordering::Acquire) {
            let (torch, zoom) = {
                let mut state = state.lock().unwrap_or_else(|e| e.into_inner());
                state.confirm_torch();
                (
                    state.torch_requested,
                    state.native_zoom_requested.clamp(0, state.max_zoom_index),
                )
            };
            let mut message = Vec::new();
            if torch != sent_torch {
                message.extend_from_slice(&[18, u8::from(torch)]);
                sent_torch = torch;
            }
            if zoom != sent_zoom {
                let steps = (zoom - sent_zoom).clamp(-64, 64);
                message.extend(std::iter::repeat_n(
                    if steps > 0 { 19 } else { 20 },
                    steps.unsigned_abs() as usize,
                ));
                sent_zoom += steps;
            }
            if !message.is_empty() {
                if let Err(error) = stream.write_all(&message) {
                    state.lock().unwrap_or_else(|e| e.into_inner()).status =
                        Some(format!("Camera control failed: {error}"));
                    break;
                }
                last_command = Instant::now();
            } else if last_command.elapsed() > Duration::from_secs(3) {
                let mut state = state.lock().unwrap_or_else(|e| e.into_inner());
                if state.torch != sent_torch || state.native_zoom_index != sent_zoom {
                    state.status = Some("The phone did not confirm the camera control.".into());
                }
            }
            thread::sleep(Duration::from_millis(40));
        }
        if sent_torch {
            let _ = stream.write_all(&[18, 0]);
        }
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_confirmations_and_limits_zoom() {
        let mut controls = CameraControls::new(Some(4.0));
        assert!(controls.max_zoom_index > 0);
        assert!(CameraControls::ratio(controls.max_zoom_index) <= 4.0);
        controls.observe("[server] Turn camera torch on");
        controls.pending_torch = Some((true, Instant::now() - Duration::from_millis(301)));
        controls.confirm_torch();
        assert!(controls.torch);
        controls.observe("[server] Set camera zoom: 1.0625");
        assert_eq!(controls.native_zoom_index, 1);
        controls.observe("[server] Camera error");
        assert!(controls.status.is_some());
        assert_eq!(CameraControls::new(Some(f64::NAN)).max_zoom_index, 0);
    }
}
