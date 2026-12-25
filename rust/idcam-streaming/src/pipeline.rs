use crate::frames::{Frame, FramePool, LatestSlot};
use idcam_core::imaging::FrameProcessor;
use idcam_core::settings::FilterSettings;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

#[derive(Clone, Copy)]
pub struct ProcessingSettings {
    pub filters: FilterSettings,
    pub filters_enabled: bool,
    pub zoom: f64,
}

impl Default for ProcessingSettings {
    fn default() -> Self {
        Self {
            filters: FilterSettings::default(),
            filters_enabled: false,
            zoom: 1.0,
        }
    }
}

impl ProcessingSettings {
    fn effective(self) -> FilterSettings {
        if self.filters_enabled {
            self.filters.clamped()
        } else {
            FilterSettings::default()
        }
    }
}

#[derive(Default)]
pub struct PipelineMetrics {
    pub processed: AtomicU64,
    pub dropped: AtomicU64,
    pub failures: AtomicU64,
    pub stale: AtomicU64,
}

/// One worker, one pending input and one pending output.
pub struct FramePipeline {
    input: LatestSlot<Frame>,
    output: LatestSlot<Frame>,
    settings: Arc<Mutex<ProcessingSettings>>,
    metrics: Arc<PipelineMetrics>,
    reset_gate: Mutex<()>,
    worker: Option<JoinHandle<()>>,
}

impl Default for FramePipeline {
    fn default() -> Self {
        Self::new()
    }
}

impl FramePipeline {
    pub fn new() -> Self {
        let input: LatestSlot<Frame> = LatestSlot::default();
        let output: LatestSlot<Frame> = LatestSlot::default();
        let settings = Arc::new(Mutex::new(ProcessingSettings::default()));
        let metrics = Arc::new(PipelineMetrics::default());
        let (reader, writer, config, stats) = (
            input.clone(),
            output.clone(),
            settings.clone(),
            metrics.clone(),
        );
        let worker = thread::spawn(move || {
            let mut processor = FrameProcessor::new();
            let mut pool: Option<FramePool> = None;
            let mut pool_size = (0, 0);
            loop {
                let Some(frame) = reader.take_timeout(Duration::from_millis(100)) else {
                    if reader.is_closed() {
                        break;
                    }
                    continue;
                };
                if frame.is_stale() {
                    stats.stale.fetch_add(1, Ordering::Relaxed);
                    stats.dropped.fetch_add(1, Ordering::Relaxed);
                    continue;
                }
                let s = *config.lock().unwrap_or_else(|e| e.into_inner());
                let filters = s.effective();
                let generation = frame.generation;
                let result = if FrameProcessor::is_identity(filters, s.zoom) {
                    Some(frame)
                } else {
                    let (w, h) = frame.dimensions();
                    if pool_size != (w, h) {
                        pool = FramePool::new(w, h, 3).ok();
                        pool_size = (w, h);
                    }
                    let Some(mut target) = pool
                        .as_ref()
                        .and_then(|p| p.acquire(frame.sequence, generation))
                    else {
                        stats.dropped.fetch_add(1, Ordering::Relaxed);
                        continue;
                    };
                    target.received = frame.received;
                    if processor
                        .process(frame.pixels(), w, h, filters, s.zoom, target.pixels_mut())
                        .is_err()
                    {
                        stats.failures.fetch_add(1, Ordering::Relaxed);
                        continue;
                    }
                    Some(target)
                };
                if let Some(frame) = result {
                    if frame.is_stale() {
                        stats.stale.fetch_add(1, Ordering::Relaxed);
                        stats.dropped.fetch_add(1, Ordering::Relaxed);
                        continue;
                    }
                    stats.processed.fetch_add(1, Ordering::Relaxed);
                    if !writer.publish(generation, frame) {
                        stats.dropped.fetch_add(1, Ordering::Relaxed);
                    }
                }
            }
            writer.close();
        });
        Self {
            input,
            output,
            settings,
            metrics,
            reset_gate: Mutex::new(()),
            worker: Some(worker),
        }
    }

    pub fn generation(&self) -> u64 {
        self.input.generation()
    }
    /// A producer can forward decoded frames without involving the UI thread.
    pub fn input_slot(&self) -> LatestSlot<Frame> {
        self.input.clone()
    }
    pub fn submit(&self, frame: Frame) -> bool {
        self.input.publish(frame.generation, frame)
    }
    pub fn output(&self) -> LatestSlot<Frame> {
        self.output.clone()
    }
    pub fn metrics(&self) -> &PipelineMetrics {
        &self.metrics
    }
    pub fn input_replaced(&self) -> u64 {
        self.input.replaced()
    }
    pub fn set_settings(&self, mut settings: ProcessingSettings) {
        settings.filters = settings.filters.clamped();
        settings.zoom = idcam_core::zoom::clamp_digital(settings.zoom);
        *self.settings.lock().unwrap_or_else(|e| e.into_inner()) = settings;
    }

    /// Frames from the previous generation cannot be published after reset.
    pub fn reset(&self) -> u64 {
        let _guard = self.reset_gate.lock().unwrap_or_else(|e| e.into_inner());
        self.output.reset();
        self.input.reset()
    }

    pub fn stop(&mut self) {
        self.input.close();
        self.output.close();
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

impl Drop for FramePipeline {
    fn drop(&mut self) {
        self.stop();
    }
}
