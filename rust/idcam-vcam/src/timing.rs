//! Sample timestamps in 100 ns units, matching Media Foundation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Tick {
    pub time: i64,
    pub duration: i64,
    pub dropped: u32,
}

#[repr(C)]
pub struct FrameClock {
    start: i64,
    fps: u32,
    index: u64,
}

impl Default for FrameClock {
    fn default() -> Self {
        Self {
            start: 0,
            fps: 30,
            index: 0,
        }
    }
}

impl FrameClock {
    pub fn index(&self) -> u64 {
        self.index
    }
    pub fn fps(&self) -> u32 {
        self.fps
    }
    pub fn reset(&mut self, now: i64, fps: u32) {
        self.start = now;
        self.fps = fps.max(1);
        self.index = 0;
    }
    fn at(&self, index: u64) -> i64 {
        ((index as u128 * 10_000_000) / self.fps as u128).min(i64::MAX as u128) as i64
    }
    pub fn due(&self) -> i64 {
        self.start.saturating_add(self.at(self.index))
    }
    pub fn wait(&self, now: i64) -> i64 {
        self.due().saturating_sub(now).max(0)
    }
    pub fn take(&mut self, now: i64) -> Tick {
        let mut dropped = 0;
        if now.saturating_sub(self.due()) > 2 * self.at(1) {
            let elapsed = now.saturating_sub(self.start).max(0) as u128;
            let target = (elapsed * self.fps as u128 / 10_000_000).min(u64::MAX as u128) as u64;
            if target > self.index {
                dropped = (target - self.index).min(u32::MAX as u64) as u32;
                self.index = target;
            }
        }
        let time = self.due();
        let next = self.index.saturating_add(1);
        let duration = self.at(next).saturating_sub(self.at(self.index));
        self.index = next;
        Tick {
            time,
            duration,
            dropped,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn no_rounding_drift_and_skip_late_frames() {
        let mut clock = FrameClock::default();
        clock.reset(100, 60);
        let mut duration = 0;
        for _ in 0..60 {
            duration += clock.take(clock.due()).duration;
        }
        assert_eq!(duration, 10_000_000);
        assert_eq!(clock.due(), 10_000_100);
        let tick = clock.take(20_000_100);
        assert_eq!(tick.dropped, 60);
        assert_eq!(tick.time, 20_000_100);
    }
}
