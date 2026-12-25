use std::sync::atomic::{fence, AtomicU32, Ordering};

pub const HEADER_SIZE: usize = 4096;
pub const MAX_WIDTH: usize = 3840;
pub const MAX_HEIGHT: usize = 2160;
pub const SLOT_COUNT: usize = 3;
pub const SLOT_CAPACITY: usize = MAX_WIDTH * MAX_HEIGHT * 4;
pub const TOTAL_SIZE: usize = HEADER_SIZE + SLOT_COUNT * SLOT_CAPACITY;
pub(crate) const MAGIC: u32 = 0x5643_4449;
pub(crate) const VERSION: u32 = 2;
pub(crate) const PID: usize = 24;
pub(crate) const ACTIVE: usize = 28;
pub(crate) const HEARTBEAT: usize = 32;
const COUNTER: usize = 36;
const LATEST: usize = 40;
const FPS: usize = 44;
const DESCRIPTORS: usize = 64;
const DESCRIPTOR_SIZE: usize = 32;

/// A view of an aligned, live v2 mapping. The owner keeps it mapped for all calls.
pub(crate) struct ProtocolView {
    base: *mut u8,
    next: u32,
}

impl ProtocolView {
    /// Copy a validated slot from a live mapping into nonoverlapping storage.
    pub(crate) unsafe fn copy_slot(&self, slot: usize, dst: *mut u8, bytes: usize) {
        std::ptr::copy_nonoverlapping(
            self.base.add(HEADER_SIZE + slot * SLOT_CAPACITY),
            dst,
            bytes,
        );
    }
    /// The caller must provide a writable, aligned mapping of TOTAL_SIZE bytes.
    pub(crate) unsafe fn new(base: *mut u8) -> Self {
        Self { base, next: 0 }
    }

    pub(crate) fn load(&self, offset: usize) -> u32 {
        // Header fields are aligned 32-bit words shared with native readers.
        unsafe { AtomicU32::from_ptr(self.base.add(offset).cast()).load(Ordering::Acquire) }
    }
    fn store(&self, offset: usize, value: u32) {
        unsafe { AtomicU32::from_ptr(self.base.add(offset).cast()).store(value, Ordering::SeqCst) }
    }
    pub(crate) fn compatible(&self) -> bool {
        self.load(0) == MAGIC
            && self.load(4) == VERSION
            && self.load(8) == SLOT_COUNT as u32
            && self.load(12) == SLOT_CAPACITY as u32
            && self.load(16) == HEADER_SIZE as u32
    }
    pub(crate) fn initialize_header(&self) {
        unsafe { std::ptr::write_bytes(self.base, 0, HEADER_SIZE) };
        self.store(4, VERSION);
        self.store(8, SLOT_COUNT as u32);
        self.store(12, SLOT_CAPACITY as u32);
        self.store(16, HEADER_SIZE as u32);
        self.store(0, MAGIC); // Publish compatibility marker last.
    }
    pub(crate) fn activate(&mut self, pid: u32, fps: u32, tick: u32) {
        self.next = self.load(LATEST).wrapping_add(1);
        self.store(PID, pid);
        self.store(FPS, fps);
        self.store(HEARTBEAT, tick);
        self.store(ACTIVE, 1);
    }
    pub(crate) fn heartbeat(&self, tick: u32) {
        self.store(HEARTBEAT, tick);
    }
    pub(crate) fn deactivate(&self) {
        self.store(ACTIVE, 0);
    }

    pub(crate) fn write(&mut self, pixels: &[u8], width: usize, height: usize, tick: u32) -> bool {
        if width < 2
            || height < 2
            || width > MAX_WIDTH
            || height > MAX_HEIGHT
            || pixels.len() != width * height * 4
        {
            return false;
        }
        let slot = self.next as usize % SLOT_COUNT;
        self.next = self.next.wrapping_add(1);
        let descriptor = DESCRIPTORS + slot * DESCRIPTOR_SIZE;
        let seq = self.load(descriptor) | 1;
        self.store(descriptor, seq);
        fence(Ordering::SeqCst);
        self.store(descriptor + 4, width as u32);
        self.store(descriptor + 8, height as u32);
        self.store(descriptor + 12, (width * 4) as u32);
        self.store(descriptor + 16, tick);
        unsafe {
            std::ptr::copy_nonoverlapping(
                pixels.as_ptr(),
                self.base.add(HEADER_SIZE + slot * SLOT_CAPACITY),
                pixels.len(),
            );
        }
        fence(Ordering::Release);
        self.store(descriptor, seq.wrapping_add(1));
        self.store(LATEST, slot as u32);
        self.store(COUNTER, self.load(COUNTER).wrapping_add(1));
        self.heartbeat(tick);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn writes_rotating_slots_with_even_sequences() {
        let mut memory = vec![0u32; TOTAL_SIZE / 4];
        memory[0..5].copy_from_slice(&[
            MAGIC,
            VERSION,
            3,
            SLOT_CAPACITY as u32,
            HEADER_SIZE as u32,
        ]);
        let mut view = unsafe { ProtocolView::new(memory.as_mut_ptr().cast()) };
        assert!(view.compatible());
        view.activate(123, 60, 10);
        for tick in 11..15 {
            assert!(view.write(&[42; 16], 2, 2, tick));
        }
        assert_eq!(view.load(COUNTER), 4);
        assert_eq!(view.load(LATEST), 1);
        assert_eq!(view.load(DESCRIPTORS + DESCRIPTOR_SIZE) % 2, 0);
        assert_eq!(view.load(DESCRIPTORS + DESCRIPTOR_SIZE + 16), 14);
        assert!(!view.write(&[0; 3], 2, 2, 15));
        view.deactivate();
        assert_eq!(view.load(ACTIVE), 0);
    }
}
