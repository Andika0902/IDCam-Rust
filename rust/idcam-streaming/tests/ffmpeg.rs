use idcam_streaming::decoder::{FfmpegDecoder, ReaderEnd};
use std::io::Write;
use std::path::Path;
use std::sync::atomic::Ordering;
use std::time::{Duration, Instant};

#[test]
#[ignore = "requires an FFmpeg executable in IDCAM_TEST_FFMPEG"]
fn decode_real_h264_fixture() {
    let executable = std::env::var_os("IDCAM_TEST_FFMPEG").expect("set IDCAM_TEST_FFMPEG");
    let mut decoder =
        FfmpegDecoder::start(Path::new(&executable), (640, 480), (320, 240), 7, 4).unwrap();
    let mut input = decoder.take_input().unwrap();
    input
        .write_all(include_bytes!("fixtures/test_640x480.h264"))
        .unwrap();
    drop(input);
    let output = decoder.output();
    let frame = output
        .take_timeout(Duration::from_secs(15))
        .expect("decoded frame");
    assert_eq!(frame.dimensions(), (320, 240));
    assert_eq!(frame.generation, 7);
    assert_eq!(frame.pixels().len(), 320 * 240 * 4);
    drop(frame);
    let deadline = Instant::now() + Duration::from_secs(15);
    while !output.is_closed() && Instant::now() < deadline {
        drop(output.take_timeout(Duration::from_millis(100)));
    }
    assert!(output.is_closed(), "decoder did not finish");
    assert!(decoder.metrics().frames_read.load(Ordering::Relaxed) > 0);
    assert_eq!(decoder.reader_end(), Some(ReaderEnd::Eof));
    decoder.stop();
}

#[test]
#[ignore = "requires an FFmpeg executable in IDCAM_TEST_FFMPEG"]
fn stop_while_pipe_is_open_does_not_hang_and_decoder_can_restart() {
    let executable = std::env::var_os("IDCAM_TEST_FFMPEG").expect("set IDCAM_TEST_FFMPEG");
    let mut first = FfmpegDecoder::start(Path::new(&executable), (640, 480), (640, 480), 1, 3)
        .expect("start first FFmpeg process");
    let _open_input = first.take_input().expect("first FFmpeg stdin");
    let started = Instant::now();
    first.stop();
    assert!(
        started.elapsed() < Duration::from_secs(2),
        "decoder stop hung"
    );
    assert!(first.output().is_closed());

    let mut restarted = FfmpegDecoder::start(Path::new(&executable), (640, 480), (320, 240), 2, 3)
        .expect("restart FFmpeg process");
    let mut input = restarted.take_input().expect("restarted FFmpeg stdin");
    input
        .write_all(include_bytes!("fixtures/test_640x480.h264"))
        .expect("write fixture after restart");
    drop(input);
    assert!(restarted
        .output()
        .take_timeout(Duration::from_secs(15))
        .is_some());
    restarted.stop();
}
