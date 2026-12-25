//! IDCam virtual camera frame transport, compatible with the v2 native readers.
pub mod modes;
pub mod pixels;
mod protocol;
pub mod queue;
pub mod reader;
pub mod scaling;
pub mod timing;
#[cfg(windows)]
mod windows;
#[cfg(windows)]
pub use windows::{BrokerMapping, SharedFrameWriter};

pub use protocol::{HEADER_SIZE, MAX_HEIGHT, MAX_WIDTH, SLOT_CAPACITY, SLOT_COUNT, TOTAL_SIZE};
