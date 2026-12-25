use idcam_core::imaging::{bgra_len, ProcessError};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

/// Maximum age after local decode completion for a frame to enter an output.
pub const MAX_FRAME_AGE: Duration = Duration::from_millis(250);

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|e| e.into_inner())
}

struct PoolInner {
    width: usize,
    height: usize,
    buffers: Mutex<Vec<Vec<u8>>>,
}

/// A fixed number of reusable BGRA buffers of one size.
#[derive(Clone)]
pub struct FramePool(Arc<PoolInner>);

impl FramePool {
    pub fn new(width: usize, height: usize, count: usize) -> Result<Self, ProcessError> {
        let len = bgra_len(width, height)?;
        Ok(Self(Arc::new(PoolInner {
            width,
            height,
            buffers: Mutex::new((0..count).map(|_| vec![0; len]).collect()),
        })))
    }

    pub fn acquire(&self, sequence: u64, generation: u64) -> Option<Frame> {
        let data = lock(&self.0.buffers).pop()?;
        Some(Frame {
            data: Some(data),
            pool: self.clone(),
            sequence,
            generation,
            received: Instant::now(),
        })
    }
}

/// The buffer returns to its pool when the final owner drops it.
pub struct Frame {
    data: Option<Vec<u8>>,
    pool: FramePool,
    pub sequence: u64,
    pub generation: u64,
    pub received: Instant,
}

impl Frame {
    pub fn is_stale_at(&self, now: Instant) -> bool {
        now.saturating_duration_since(self.received) > MAX_FRAME_AGE
    }

    pub fn is_stale(&self) -> bool {
        self.is_stale_at(Instant::now())
    }

    pub fn dimensions(&self) -> (usize, usize) {
        (self.pool.0.width, self.pool.0.height)
    }
    pub fn pixels(&self) -> &[u8] {
        self.data.as_deref().expect("live frame")
    }
    pub fn pixels_mut(&mut self) -> &mut [u8] {
        self.data.as_deref_mut().expect("live frame")
    }
}

impl Drop for Frame {
    fn drop(&mut self) {
        if let Some(data) = self.data.take() {
            lock(&self.pool.0.buffers).push(data);
        }
    }
}

struct SlotState<T> {
    pending: Option<T>,
    generation: u64,
    closed: bool,
    replaced: u64,
}

struct SlotInner<T> {
    state: Mutex<SlotState<T>>,
    ready: Condvar,
}

/// One pending item. Reset invalidates publishers from previous sessions.
pub struct LatestSlot<T>(Arc<SlotInner<T>>);

impl<T> Clone for LatestSlot<T> {
    fn clone(&self) -> Self {
        Self(self.0.clone())
    }
}

impl<T> Default for LatestSlot<T> {
    fn default() -> Self {
        Self(Arc::new(SlotInner {
            state: Mutex::new(SlotState {
                pending: None,
                generation: 0,
                closed: false,
                replaced: 0,
            }),
            ready: Condvar::new(),
        }))
    }
}

impl<T> LatestSlot<T> {
    pub fn generation(&self) -> u64 {
        lock(&self.0.state).generation
    }
    pub fn replaced(&self) -> u64 {
        lock(&self.0.state).replaced
    }
    pub fn is_closed(&self) -> bool {
        lock(&self.0.state).closed
    }

    pub fn publish(&self, generation: u64, item: T) -> bool {
        let mut state = lock(&self.0.state);
        if state.closed || state.generation != generation {
            return false;
        }
        let old = state.pending.replace(item);
        if old.is_some() {
            state.replaced += 1;
        }
        self.0.ready.notify_one();
        drop(state);
        drop(old);
        true
    }

    pub fn take_timeout(&self, timeout: Duration) -> Option<T> {
        let state = lock(&self.0.state);
        let (mut state, _) = self
            .0
            .ready
            .wait_timeout_while(state, timeout, |s| s.pending.is_none() && !s.closed)
            .unwrap_or_else(|e| e.into_inner());
        state.pending.take()
    }

    pub fn reset(&self) -> u64 {
        let mut state = lock(&self.0.state);
        state.generation = state.generation.wrapping_add(1);
        let old = state.pending.take();
        let generation = state.generation;
        self.0.ready.notify_all();
        drop(state);
        drop(old);
        generation
    }

    /// Prevent new publications and wake readers. A pending item can still be drained.
    pub fn close(&self) {
        lock(&self.0.state).closed = true;
        self.0.ready.notify_all();
    }
}
