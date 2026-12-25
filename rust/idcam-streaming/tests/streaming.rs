use idcam_core::settings::FilterSettings;
use idcam_streaming::fanout::FrameFanOut;
use idcam_streaming::frames::{FramePool, LatestSlot};
use idcam_streaming::pipeline::{FramePipeline, ProcessingSettings};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

const WAIT: Duration = Duration::from_secs(2);

#[test]
fn fanout_consumers_are_independent_and_share_ownership() {
    let fanout = FrameFanOut::default();
    let pool = FramePool::new(2, 2, 3).unwrap();
    let preview = fanout.preview();
    let camera = fanout.virtual_camera();
    assert!(fanout.publish(pool.acquire(1, 0).unwrap()));
    let first = preview.take_timeout(WAIT).unwrap();
    assert!(fanout.publish(pool.acquire(2, 0).unwrap()));
    let latest = camera.take_timeout(WAIT).unwrap();
    assert_eq!(latest.sequence, 2);
    assert_eq!(camera.replaced(), 1);
    assert_eq!(first.sequence, 1);
    let generation = fanout.reset();
    assert!(!fanout.publish(pool.acquire(3, 0).unwrap()));
    assert!(fanout.publish(pool.acquire(4, generation).unwrap()));
    fanout.close();
}

#[test]
fn pool_returns_buffers_only_after_last_owner() {
    let pool = FramePool::new(2, 2, 1).unwrap();
    let frame = Arc::new(pool.acquire(1, 0).unwrap());
    let second = frame.clone();
    drop(frame);
    assert!(pool.acquire(2, 0).is_none());
    drop(second);
    assert!(pool.acquire(3, 0).is_some());
}

#[test]
fn latest_slot_replaces_and_rejects_old_sessions() {
    let slot = LatestSlot::default();
    assert!(slot.publish(0, 1));
    assert!(slot.publish(0, 2));
    assert_eq!(slot.replaced(), 1);
    assert_eq!(slot.take_timeout(WAIT), Some(2));
    let generation = slot.reset();
    assert!(!slot.publish(0, 3));
    assert!(slot.publish(generation, 4));
    slot.close();
    assert!(!slot.publish(generation, 5));
    assert_eq!(slot.take_timeout(WAIT), Some(4));
    assert_eq!(slot.take_timeout(WAIT), None);
}

#[test]
fn close_wakes_waiters() {
    let slot: LatestSlot<u8> = LatestSlot::default();
    let reader = slot.clone();
    let worker = thread::spawn(move || reader.take_timeout(Duration::from_secs(30)));
    slot.close();
    assert_eq!(worker.join().unwrap(), None);
}

#[test]
fn pipeline_processes_and_rejects_previous_generation() {
    let mut pipeline = FramePipeline::new();
    let pool = FramePool::new(2, 2, 4).unwrap();
    let mut old = pool.acquire(1, 0).unwrap();
    old.pixels_mut().fill(100);
    let generation = pipeline.reset();
    assert!(!pipeline.submit(old));
    pipeline.set_settings(ProcessingSettings {
        filters: FilterSettings {
            brightness: 40,
            ..Default::default()
        },
        filters_enabled: true,
        zoom: 1.0,
    });
    let mut frame = pool.acquire(2, generation).unwrap();
    frame.pixels_mut().fill(100);
    assert!(pipeline.submit(frame));
    let output = pipeline.output().take_timeout(WAIT).unwrap();
    assert_eq!(output.sequence, 2);
    assert!(output.pixels()[0] > 100);
    assert_eq!(output.pixels()[3], 100);
    pipeline.stop();
}

#[test]
fn pipeline_identity_preserves_buffer() {
    let pipeline = FramePipeline::new();
    let pool = FramePool::new(2, 2, 2).unwrap();
    let mut frame = pool.acquire(1, pipeline.generation()).unwrap();
    frame.pixels_mut().fill(42);
    let address = frame.pixels().as_ptr() as usize;
    assert!(pipeline.submit(frame));
    let out = pipeline.output().take_timeout(WAIT).unwrap();
    assert_eq!(out.pixels().as_ptr() as usize, address);
    assert!(out.pixels().iter().all(|&v| v == 42));
}

#[test]
fn stale_frames_are_dropped_and_fresh_frames_still_flow() {
    use idcam_streaming::frames::MAX_FRAME_AGE;
    use std::sync::atomic::Ordering;

    let pipeline = FramePipeline::new();
    let pool = FramePool::new(2, 2, 4).unwrap();
    let mut stale = pool.acquire(1, 0).unwrap();
    stale.received = Instant::now() - MAX_FRAME_AGE - Duration::from_millis(1);
    assert!(pipeline.submit(stale));
    let deadline = Instant::now() + WAIT;
    while pipeline.metrics().stale.load(Ordering::Relaxed) == 0 && Instant::now() < deadline {
        thread::sleep(Duration::from_millis(1));
    }
    assert_eq!(pipeline.metrics().stale.load(Ordering::Relaxed), 1);
    assert!(pipeline.submit(pool.acquire(2, 0).unwrap()));
    assert_eq!(pipeline.output().take_timeout(WAIT).unwrap().sequence, 2);
}

#[test]
fn stalled_outputs_discard_old_frames_independently() {
    use idcam_streaming::frames::MAX_FRAME_AGE;

    let fanout = FrameFanOut::default();
    let pool = FramePool::new(2, 2, 3).unwrap();
    let mut stale = pool.acquire(1, 0).unwrap();
    stale.received = Instant::now() - MAX_FRAME_AGE - Duration::from_millis(1);
    assert!(fanout.publish(stale));
    assert!(fanout.take_preview(Duration::ZERO).is_none());
    assert!(fanout.take_virtual_camera(Duration::ZERO).is_none());
    assert_eq!(fanout.stale_counts(), (1, 1));
    assert!(fanout.publish(pool.acquire(2, 0).unwrap()));
    assert_eq!(fanout.take_preview(Duration::ZERO).unwrap().sequence, 2);
    assert_eq!(
        fanout.take_virtual_camera(Duration::ZERO).unwrap().sequence,
        2
    );
}

#[test]
fn slow_consumer_keeps_only_latest_frame_under_repeated_delivery() {
    let fanout = FrameFanOut::default();
    let pool = FramePool::new(2, 2, 4).unwrap();
    let mut held = None;
    for sequence in 0..10_000 {
        let mut frame = pool
            .acquire(sequence, 0)
            .expect("bounded pool has a free buffer");
        frame.pixels_mut().fill((sequence % 256) as u8);
        assert!(fanout.publish(frame));
        if sequence == 10 {
            held = fanout.take_preview(Duration::ZERO);
        }
    }
    let held = held.expect("preview retained its frame");
    assert_eq!(held.sequence, 10);
    assert!(held.pixels().iter().all(|&pixel| pixel == 10));
    let latest = fanout
        .take_virtual_camera(Duration::ZERO)
        .expect("latest frame");
    assert_eq!(latest.sequence, 9_999);
    assert_eq!(fanout.virtual_camera().replaced(), 9_999);
    fanout.close();
}
