# Rust migration

## Current scope

The Cargo workspace contains a portable `idcam-core` library. It ports the
zoom calculations from `ZoomMath.cs`, filter settings from `FilterSettings.cs`,
the settings model and validation, BGRA composition, and the processing stages
from `FrameProcessor.cs`.

The processor supports identity copies, digital zoom with bilinear sampling,
color adjustment, saturation, and sharpening. It reuses scratch buffers and
lookup tables across calls. The Rust implementation currently uses scalar
processing. Its input validation rejects invalid filters and non-finite zoom.
The zoom helper treats non-finite camera maxima as unavailable.

The workspace also contains `idcam-streaming`, with a bounded frame pool,
latest-frame slots, independent consumer fan-out, a processing worker and an
FFmpeg subprocess decoder. It also ports ADB device-list and mDNS endpoint
parsers, Android display-size parsing and the pure scrcpy camera argument
builder. The desktop can locate ADB and list devices on a bounded background
worker. USB startup now pushes the pinned scrcpy server, probes the phone's
camera list, creates an ADB forward, launches the scrcpy camera server,
retries the initial video handshake, reads H.264 SPS dimensions and feeds the
stream to FFmpeg. A physical-device test starts the USB camera and receives a
decoded preview frame. ADB wireless pair/connect/disconnect commands are now
available from the Connection settings page; network pairing has not been
tested. Dropping camera-start or Wi-Fi action UI jobs now requests cancellation;
ADB push, camera enumeration, port forwarding and Wi-Fi actions can cancel a
running child process. Tests cover in-flight and pre-canceled ADB commands,
job-drop cancellation, and the pre-canceled start fast path. The desktop exposes
rotation, mirroring, aspect ratio and filter controls and saves settings on
request under
`%LOCALAPPDATA%\IDCam-Rust\settings.json`.
Desktop logging uses tracing with daily rotation and a seven-file retention
limit under `%LOCALAPPDATA%\IDCam-Rust\logs`. Pipeline counters are logged
periodically while a session is active. Frames older than 250 ms since local
decode completion are discarded by the pipeline and each output. Counters
record these drops. This age excludes Android capture and transport time.
The FFmpeg fixture and stop/restart integration tests passed locally.

The `idcam-vcam` library implements the v2 frame writer and can create the
same named mapping with the existing ACL, header and triple-buffer protocol
when no broker mapping exists. It also ports pixel conversion, mode
descriptions and sample timing. The `idcam-broker` crate is now the Windows
Service host for that exact mapping. It owns mapping creation, ACL application,
header validation and clean stop/unmap. `scripts/build-release.ps1` and
`scripts/install-shared-memory-broker.ps1` build this Rust service and retain
the installed filename expected by existing deployment scripts. The old C#
broker project was removed from the solution and source tree.

## Native camera migration status

The Rust desktop uses egui. The Rust native library implements DirectShow
registration, DLL exports, class dispatch and object counts, DirectShow pin
and media-type enumerators, Media Foundation activation and media-type
helpers. The frame reader, pixel conversion, scaling, timing and bounded
request queue also have Rust implementations.

The DirectShow filter and pin implementations and Media Foundation media
source and stream implementations still compile from C++ in the Rust-enabled
build. A small C++ DLL loader bridge connects these objects to the Rust
exports. The optional legacy C++ build remains available through
`IDCAM_RUST_PIXELS=OFF`. These files cannot yet be removed. The desktop
virtual-camera settings still lack the original driver's install/repair and
remove controls.

Build and diagnostic tests do not establish full feature parity. Windows
consumer testing with OBS and Discord, driver installation and removal,
and real Android capture remain necessary. No installer was built.

## Run the Rust desktop build

```powershell
cargo run --release -p idcam-desktop
```

Connect and authorize an Android phone with USB debugging enabled. Keep the
scrcpy server asset at `tools/scrcpy/scrcpy-server-v5.0.1`, ensure FFmpeg is
available on `PATH`, and use Turn camera on. IDCam probes for the selected
front/back camera before starting capture. The latest-frame preview can skip
frames.

The FFmpeg integration test uses the existing H.264 fixture and requires a
local FFmpeg executable.

```powershell
$env:IDCAM_TEST_FFMPEG = (Get-Command ffmpeg).Source
cargo test -p idcam-streaming --test ffmpeg -- --ignored
```

## Build and test

Install Rust 1.88 or newer, then run from the repository root.

```powershell
cargo test --workspace
cargo build --release --workspace
cargo fmt --all -- --check
cargo clippy --workspace --all-targets -- -D warnings
cargo run --release -p idcam-core --example processing_bench
```

To build the native servers with the Rust components enabled:

```powershell
cmake -S native/vcam -B target/native-rust -A x64 -DIDCAM_RUST_PIXELS=ON -DIDCAM_VCAM_TESTS=ON
cmake --build target/native-rust --config Release --parallel 4
ctest --test-dir target/native-rust -C Release --output-on-failure
```

This builds DLLs under `target/native-rust/Release`. It does not register
them or install anything. The desktop executable is built at
`target/x86_64-pc-windows-msvc/release/idcam-desktop.exe (when built with --target x86_64-pc-windows-msvc)`.

The example measures synthetic 1080p processing on the local CPU. It does not
measure camera, display, transport, or virtual camera latency. Its 20 samples
are a quick local check and are insufficient for production latency claims.

## Initial synthetic measurement

One local Windows release run at 1920×1080, with 20 frames per case:

| Processing | FPS | p50 (ms) | p95 (ms) |
| --- | ---: | ---: | ---: |
| Identity copy | 431.2 | 2.08 | 4.84 |
| Color adjustment | 103.0 | 9.75 | 13.16 |
| Zoom, color, sharpening | 14.8 | 67.84 | 76.06 |

These are Rust-only measurements. No C# comparison or end-to-end camera
measurement was made. The combined scalar path misses the 60 FPS target in
this run and needs profiling before optimization.

## Next steps

1. Compare Rust output against fixtures generated by the existing C# processor,
   including rounding, edges, and all filter combinations.
2. Complete live Android capture integration and validate the connected
   preview and virtual camera paths with a real device.
3. Complete the remaining desktop controls, settings and device lifecycle.
4. Port the DirectShow filter and pins and Media Foundation source and stream
   to Rust, then validate with real OBS and Discord consumers.
5. Compare against the C# application after device and end-to-end tests
   establish feature parity. Build only; no installer is requested.
