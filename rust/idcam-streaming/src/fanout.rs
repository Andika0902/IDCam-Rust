use crate::frames::{Frame, LatestSlot};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

/// Independent latest-frame slots for preview and virtual camera consumers.
/// The pooled buffer is returned only after both consumers release their Arc.
pub struct FrameFanOut {
    slots: [LatestSlot<Arc<Frame>>; 2],
    gate: Mutex<()>,
    stale: [AtomicU64; 2],
}

impl Default for FrameFanOut {
    fn default() -> Self {
        Self {
            slots: [LatestSlot::default(), LatestSlot::default()],
            gate: Mutex::new(()),
            stale: [AtomicU64::new(0), AtomicU64::new(0)],
        }
    }
}

impl FrameFanOut {
    pub fn preview(&self) -> LatestSlot<Arc<Frame>> {
        self.slots[0].clone()
    }
    pub fn virtual_camera(&self) -> LatestSlot<Arc<Frame>> {
        self.slots[1].clone()
    }
    fn take_fresh(&self, index: usize, timeout: Duration) -> Option<Arc<Frame>> {
        let frame = self.slots[index].take_timeout(timeout)?;
        if frame.is_stale() {
            self.stale[index].fetch_add(1, Ordering::Relaxed);
            None
        } else {
            Some(frame)
        }
    }

    pub fn take_preview(&self, timeout: Duration) -> Option<Arc<Frame>> {
        self.take_fresh(0, timeout)
    }

    pub fn take_virtual_camera(&self, timeout: Duration) -> Option<Arc<Frame>> {
        self.take_fresh(1, timeout)
    }

    pub fn stale_counts(&self) -> (u64, u64) {
        (
            self.stale[0].load(Ordering::Relaxed),
            self.stale[1].load(Ordering::Relaxed),
        )
    }
    pub fn generation(&self) -> u64 {
        self.slots[0].generation()
    }

    pub fn publish(&self, frame: Frame) -> bool {
        let _guard = self.gate.lock().unwrap_or_else(|e| e.into_inner());
        let generation = frame.generation;
        let shared = Arc::new(frame);
        let preview = self.slots[0].publish(generation, shared.clone());
        let camera = self.slots[1].publish(generation, shared);
        preview && camera
    }

    pub fn reset(&self) -> u64 {
        let _guard = self.gate.lock().unwrap_or_else(|e| e.into_inner());
        let generation = self.slots[0].reset();
        self.slots[1].reset();
        generation
    }

    pub fn close(&self) {
        let _guard = self.gate.lock().unwrap_or_else(|e| e.into_inner());
        for slot in &self.slots {
            slot.close();
        }
    }
}
