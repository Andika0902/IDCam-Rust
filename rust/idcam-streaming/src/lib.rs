//! Bounded frame delivery and FFmpeg decoding for IDCam.
pub mod adb;
pub mod adb_runtime;
pub mod decoder;
pub mod fanout;
pub mod frames;
pub mod h264;
pub mod metrics;
pub mod pipeline;
mod process;
pub mod scrcpy;
