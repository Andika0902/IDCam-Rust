use idcam_core::settings::LogVerbosity;
use std::path::Path;
use std::sync::OnceLock;
use tracing_appender::non_blocking::WorkerGuard;
use tracing_subscriber::filter::LevelFilter;
use tracing_subscriber::layer::SubscriberExt;
use tracing_subscriber::reload;
use tracing_subscriber::util::SubscriberInitExt;

static LEVEL: OnceLock<reload::Handle<LevelFilter, tracing_subscriber::Registry>> = OnceLock::new();

fn level(verbosity: LogVerbosity) -> LevelFilter {
    match verbosity {
        LogVerbosity::Warning => LevelFilter::WARN,
        LogVerbosity::Information => LevelFilter::INFO,
        LogVerbosity::Debug => LevelFilter::DEBUG,
    }
}

/// Keep the returned guard alive until the application exits.
pub fn initialize(directory: &Path) -> Option<WorkerGuard> {
    let appender = tracing_appender::rolling::Builder::new()
        .rotation(tracing_appender::rolling::Rotation::DAILY)
        .filename_prefix("idcam-rust")
        .filename_suffix("log")
        .max_log_files(7)
        .build(directory)
        .ok()?;
    let (writer, guard) = tracing_appender::non_blocking(appender);
    let (filter, handle) = reload::Layer::new(level(LogVerbosity::Information));
    let output = tracing_subscriber::fmt::layer()
        .with_ansi(false)
        .with_writer(writer)
        .with_target(true);
    tracing_subscriber::registry()
        .with(filter)
        .with(output)
        .try_init()
        .ok()?;
    let _ = LEVEL.set(handle);
    Some(guard)
}

pub fn set_verbosity(verbosity: LogVerbosity) {
    if let Some(handle) = LEVEL.get() {
        let _ = handle.reload(level(verbosity));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn verbosity_maps_to_expected_levels() {
        assert_eq!(level(LogVerbosity::Warning), LevelFilter::WARN);
        assert_eq!(level(LogVerbosity::Information), LevelFilter::INFO);
        assert_eq!(level(LogVerbosity::Debug), LevelFilter::DEBUG);
    }
}
