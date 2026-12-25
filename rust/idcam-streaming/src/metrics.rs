use std::collections::VecDeque;
use std::sync::Mutex;
use std::time::Duration;

const WINDOW: usize = 512;

/// Bounded recent latency samples. Values describe the caller's local clock domain.
#[derive(Default)]
pub struct LatencyWindow(Mutex<VecDeque<u64>>);

#[derive(Debug, Clone, Copy, Default)]
pub struct LatencySummary {
    pub count: usize,
    pub min_us: u64,
    pub avg_us: u64,
    pub p50_us: u64,
    pub p95_us: u64,
    pub p99_us: u64,
    pub max_us: u64,
}

impl LatencyWindow {
    pub fn record(&self, duration: Duration) {
        let value = duration.as_micros().min(u64::MAX as u128) as u64;
        let mut samples = self.0.lock().unwrap_or_else(|error| error.into_inner());
        if samples.len() == WINDOW {
            samples.pop_front();
        }
        samples.push_back(value);
    }

    pub fn summary(&self) -> LatencySummary {
        let mut samples = self
            .0
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .iter()
            .copied()
            .collect::<Vec<_>>();
        if samples.is_empty() {
            return LatencySummary::default();
        }
        samples.sort_unstable();
        let percentile = |p: usize| samples[((samples.len() - 1) * p).div_ceil(100)];
        let sum = samples.iter().map(|value| *value as u128).sum::<u128>();
        LatencySummary {
            count: samples.len(),
            min_us: samples[0],
            avg_us: (sum / samples.len() as u128) as u64,
            p50_us: percentile(50),
            p95_us: percentile(95),
            p99_us: percentile(99),
            max_us: *samples.last().unwrap(),
        }
    }
}
