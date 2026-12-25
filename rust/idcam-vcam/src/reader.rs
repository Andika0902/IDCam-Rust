use crate::protocol::{ProtocolView, ACTIVE, HEARTBEAT, SLOT_CAPACITY, SLOT_COUNT};
use crate::{MAX_HEIGHT, MAX_WIDTH};
use std::sync::atomic::{fence, Ordering};

const COUNTER: usize = 36;
const LATEST: usize = 40;
const FPS: usize = 44;
const DESCRIPTORS: usize = 64;
const DESCRIPTOR_SIZE: usize = 32;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReadResult {
    NoFrame,
    Unchanged,
    Updated,
    Torn,
    BufferTooSmall,
}

#[derive(Debug, Default, Clone, Copy)]
#[repr(C)]
pub struct FrameInfo {
    pub width: u32,
    pub height: u32,
    pub bytes: usize,
}

/// Reads a live v2 mapping. The mapping owner must keep it mapped until this
/// reader is dropped. Each reader is used exclusively by one consumer thread.
pub struct FrameReader {
    view: ProtocolView,
    last_counter: Option<u32>,
}

impl FrameReader {
    /// # Safety
    /// `base` must point to an aligned, readable mapping of at least
    /// `TOTAL_SIZE` bytes, which must outlive this reader.
    pub unsafe fn attach(base: *const u8, size: usize) -> Option<Self> {
        if base.is_null() || size < crate::TOTAL_SIZE || !(base as usize).is_multiple_of(4) {
            return None;
        }
        let view = ProtocolView::new(base.cast_mut());
        view.compatible().then_some(Self {
            view,
            last_counter: None,
        })
    }

    pub fn writer_alive(&self, now: u32) -> bool {
        self.view.load(ACTIVE) == 1 && now.wrapping_sub(self.view.load(HEARTBEAT)) <= 2_000
    }

    pub fn nominal_fps(&self) -> u32 {
        self.view.load(FPS)
    }

    pub fn latest_counter(&self) -> u32 {
        self.view.load(COUNTER)
    }

    pub fn current_stale_threshold(&self) -> u32 {
        Self::stale_threshold_ms(self.nominal_fps())
    }

    pub fn stale_threshold_ms(fps: u32) -> u32 {
        let fps = if (1..=240).contains(&fps) { fps } else { 30 };
        (12_000 / fps).clamp(250, 1_000)
    }

    pub fn latest_age_ms(&self, now: u32) -> Option<u32> {
        if self.latest_counter() == 0 {
            return None;
        }
        let slot = self.view.load(LATEST) as usize % SLOT_COUNT;
        let stamp = self.view.load(DESCRIPTORS + slot * DESCRIPTOR_SIZE + 16);
        Some((now.wrapping_sub(stamp) as i32).max(0) as u32)
    }

    pub fn healthy(&self, now: u32) -> bool {
        self.writer_alive(now)
            && self
                .latest_age_ms(now)
                .is_none_or(|age| age <= Self::stale_threshold_ms(self.nominal_fps()))
    }

    /// Copy a stable frame into caller-owned storage. On BufferTooSmall, info
    /// contains the required size and the counter is not advanced.
    pub fn read(&mut self, dst: &mut [u8], info: &mut FrameInfo) -> ReadResult {
        let counter = self.latest_counter();
        if counter == 0 {
            return ReadResult::NoFrame;
        }
        if self.last_counter == Some(counter) {
            return ReadResult::Unchanged;
        }
        for _ in 0..4 {
            let slot = self.view.load(LATEST) as usize % SLOT_COUNT;
            let desc = DESCRIPTORS + slot * DESCRIPTOR_SIZE;
            let before = self.view.load(desc);
            if before & 1 != 0 {
                continue;
            }
            let width = self.view.load(desc + 4);
            let height = self.view.load(desc + 8);
            let stride = self.view.load(desc + 12);
            if width < 2
                || height < 2
                || width as usize > MAX_WIDTH
                || height as usize > MAX_HEIGHT
                || stride != width * 4
            {
                if self.view.load(desc) == before {
                    return ReadResult::NoFrame;
                }
                continue;
            }
            let bytes = width as usize * height as usize * 4;
            if bytes > SLOT_CAPACITY {
                return ReadResult::NoFrame;
            }
            *info = FrameInfo {
                width,
                height,
                bytes,
            };
            if dst.len() < bytes {
                return ReadResult::BufferTooSmall;
            }
            // The producer publishes an even sequence after writing the pixels.
            // The mapping remains live for the duration of the copy.
            unsafe {
                self.view.copy_slot(slot, dst.as_mut_ptr(), bytes);
            }
            fence(Ordering::Acquire);
            if self.view.load(desc) == before {
                self.last_counter = Some(counter);
                return ReadResult::Updated;
            }
        }
        ReadResult::Torn
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::{MAGIC, VERSION};
    use crate::{HEADER_SIZE, TOTAL_SIZE};

    #[test]
    fn reads_writer_frames_and_checks_lifetime_and_age() {
        let mut memory = vec![0u32; TOTAL_SIZE / 4];
        memory[..5].copy_from_slice(&[
            MAGIC,
            VERSION,
            SLOT_COUNT as u32,
            SLOT_CAPACITY as u32,
            HEADER_SIZE as u32,
        ]);
        let base = memory.as_mut_ptr().cast::<u8>();
        let mut writer = unsafe { ProtocolView::new(base) };
        let mut reader = unsafe { FrameReader::attach(base, TOTAL_SIZE) }.unwrap();
        let mut info = FrameInfo::default();
        assert_eq!(reader.read(&mut [], &mut info), ReadResult::NoFrame);
        writer.activate(123, 30, 100);
        assert!(reader.healthy(100));
        assert!(writer.write(&[42; 16], 2, 2, 110));
        assert_eq!(reader.read(&mut [], &mut info), ReadResult::BufferTooSmall);
        assert_eq!((info.width, info.height, info.bytes), (2, 2, 16));
        let mut pixels = [0; 16];
        assert_eq!(reader.read(&mut pixels, &mut info), ReadResult::Updated);
        assert_eq!(pixels, [42; 16]);
        assert_eq!(reader.read(&mut pixels, &mut info), ReadResult::Unchanged);
        assert_eq!(reader.latest_age_ms(510), Some(400));
        assert!(reader.healthy(510));
        assert!(!reader.healthy(511));
        assert!(!reader.writer_alive(2111));
        assert_eq!(FrameReader::stale_threshold_ms(60), 250);
        assert_eq!(FrameReader::stale_threshold_ms(15), 800);
        writer.deactivate();
        assert!(!reader.healthy(110));
    }

    #[test]
    fn rejects_short_and_incompatible_mappings() {
        let memory = [0u32; 16];
        let base = memory.as_ptr().cast::<u8>();
        assert!(unsafe { FrameReader::attach(base, 64) }.is_none());
        // A full-sized mapping is required before even the header is inspected.
        assert!(unsafe { FrameReader::attach(std::ptr::null(), TOTAL_SIZE) }.is_none());
    }
}
