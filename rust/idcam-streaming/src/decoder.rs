use crate::frames::{Frame, FramePool, LatestSlot};
use crate::process::background_command;
use idcam_core::imaging::bgra_len;
use std::collections::VecDeque;
use std::io::{self, BufRead, BufReader, Read, Write};
use std::path::Path;
use std::process::{Child, ChildStdin, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Instant;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReaderEnd {
    Eof,
    TruncatedFrame,
    Io(io::ErrorKind),
}

#[derive(Default)]
pub struct DecoderMetrics {
    pub frames_read: AtomicU64,
    pub pool_drops: AtomicU64,
    pub read_nanoseconds: AtomicU64,
}

/// H.264 Annex-B input. Writes can block on FFmpeg's stdin.
pub struct DecoderInput(ChildStdin);

impl Write for DecoderInput {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.0.write(bytes)
    }
    fn flush(&mut self) -> io::Result<()> {
        self.0.flush()
    }
}

/// Owns the FFmpeg process and its BGRA reader thread.
pub struct FfmpegDecoder {
    child: Child,
    input: Option<DecoderInput>,
    output: LatestSlot<Frame>,
    reader: Option<JoinHandle<()>>,
    metrics: Arc<DecoderMetrics>,
    end: Arc<Mutex<Option<ReaderEnd>>>,
    errors: Arc<Mutex<VecDeque<String>>>,
    stderr_reader: Option<JoinHandle<()>>,
}

impl FfmpegDecoder {
    pub fn start(
        executable: &Path,
        source: (usize, usize),
        output_size: (usize, usize),
        generation: u64,
        pool_count: usize,
    ) -> io::Result<Self> {
        Self::start_with_pacing(
            executable,
            source,
            output_size,
            generation,
            pool_count,
            false,
        )
    }

    /// Pace a file-backed input at its declared frame rate for preview.
    pub fn start_realtime(
        executable: &Path,
        source: (usize, usize),
        output_size: (usize, usize),
        generation: u64,
        pool_count: usize,
    ) -> io::Result<Self> {
        Self::start_with_pacing(
            executable,
            source,
            output_size,
            generation,
            pool_count,
            true,
        )
    }

    fn start_with_pacing(
        executable: &Path,
        source: (usize, usize),
        output_size: (usize, usize),
        generation: u64,
        pool_count: usize,
        realtime: bool,
    ) -> io::Result<Self> {
        let len = bgra_len(output_size.0, output_size.1).map_err(|_| {
            io::Error::new(io::ErrorKind::InvalidInput, "invalid output dimensions")
        })?;
        bgra_len(source.0, source.1).map_err(|_| {
            io::Error::new(io::ErrorKind::InvalidInput, "invalid source dimensions")
        })?;
        if pool_count < 2 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "at least two buffers required",
            ));
        }
        let pool = FramePool::new(output_size.0, output_size.1, pool_count)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "invalid frame pool"))?;
        let mut command = background_command(executable);
        command.args([
            "-hide_banner",
            "-loglevel",
            "error",
            "-flags",
            "low_delay",
            "-probesize",
            "32768",
            "-analyzeduration",
            "0",
            "-f",
            "h264",
        ]);
        if realtime {
            command.arg("-re");
        }
        command.args(["-i", "pipe:0"]);
        if source != output_size {
            command.args([
                "-vf",
                &format!(
                    "scale={}:{}:flags=fast_bilinear",
                    output_size.0, output_size.1
                ),
            ]);
        }
        command.args([
            "-pix_fmt",
            "bgra",
            "-fps_mode",
            "passthrough",
            "-flush_packets",
            "1",
            "-f",
            "rawvideo",
            "pipe:1",
        ]);
        command
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        let mut child = command.spawn()?;
        let input = child.stdin.take().map(DecoderInput);
        let mut stdout = child.stdout.take().expect("piped stdout");
        let stderr = child.stderr.take().expect("piped stderr");
        let errors = Arc::new(Mutex::new(VecDeque::with_capacity(32)));
        let error_ring = errors.clone();
        let stderr_reader = thread::Builder::new()
            .name("idcam-ffmpeg-stderr".into())
            .spawn(move || {
                for line in BufReader::new(stderr).lines().map_while(Result::ok) {
                    let mut ring = error_ring.lock().unwrap_or_else(|e| e.into_inner());
                    if ring.len() == 32 {
                        ring.pop_front();
                    }
                    ring.push_back(line.chars().take(1024).collect());
                }
            })?;
        let output: LatestSlot<Frame> = LatestSlot::default();
        let writer = output.clone();
        let metrics = Arc::new(DecoderMetrics::default());
        let stats = metrics.clone();
        let end = Arc::new(Mutex::new(None));
        let result = end.clone();
        let reader = thread::Builder::new()
            .name("idcam-ffmpeg-reader".into())
            .spawn(move || {
                let mut discard = vec![0; len];
                let mut sequence = 0;
                let reason = loop {
                    let mut frame = pool.acquire(sequence, generation);
                    let buffer = match frame.as_mut() {
                        Some(frame) => frame.pixels_mut(),
                        None => &mut discard,
                    };
                    let start = Instant::now();
                    let mut filled = 0;
                    let failure = loop {
                        match stdout.read(&mut buffer[filled..]) {
                            Ok(0) => {
                                break Some(if filled == 0 {
                                    ReaderEnd::Eof
                                } else {
                                    ReaderEnd::TruncatedFrame
                                })
                            }
                            Ok(n) => {
                                filled += n;
                                if filled == len {
                                    break None;
                                }
                            }
                            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                            Err(e) => break Some(ReaderEnd::Io(e.kind())),
                        }
                    };
                    if let Some(reason) = failure {
                        break reason;
                    }
                    stats.read_nanoseconds.fetch_add(
                        start.elapsed().as_nanos().min(u64::MAX as u128) as u64,
                        Ordering::Relaxed,
                    );
                    stats.frames_read.fetch_add(1, Ordering::Relaxed);
                    if let Some(mut frame) = frame {
                        frame.received = Instant::now();
                        writer.publish(0, frame);
                    } else {
                        stats.pool_drops.fetch_add(1, Ordering::Relaxed);
                    }
                    sequence += 1;
                };
                *result.lock().unwrap_or_else(|e| e.into_inner()) = Some(reason);
                writer.close();
            });
        let reader = match reader {
            Ok(reader) => reader,
            Err(error) => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(error);
            }
        };
        Ok(Self {
            child,
            input,
            output,
            reader: Some(reader),
            metrics,
            end,
            errors,
            stderr_reader: Some(stderr_reader),
        })
    }

    pub fn take_input(&mut self) -> Option<DecoderInput> {
        self.input.take()
    }
    pub fn output(&self) -> LatestSlot<Frame> {
        self.output.clone()
    }
    pub fn metrics(&self) -> &DecoderMetrics {
        &self.metrics
    }
    pub fn reader_end(&self) -> Option<ReaderEnd> {
        *self.end.lock().unwrap_or_else(|e| e.into_inner())
    }
    pub fn recent_errors(&self) -> Vec<String> {
        self.errors
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .cloned()
            .collect()
    }

    /// Stop the process first so a blocked pipe read or write can finish.
    pub fn stop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
        self.input.take();
        if let Some(reader) = self.reader.take() {
            let _ = reader.join();
        }
        if let Some(reader) = self.stderr_reader.take() {
            let _ = reader.join();
        }
        self.output.close();
    }
}

impl Drop for FfmpegDecoder {
    fn drop(&mut self) {
        self.stop();
    }
}
