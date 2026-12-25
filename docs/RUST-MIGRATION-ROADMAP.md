# IDCam Rust Migration Roadmap

This file is the persistent checklist for the Rust migration. Update the status
and evidence here after each migration stage. “Done” means source and build
integration are present; Windows device/consumer validation is tracked
separately and must not be inferred from a successful compile.

## Migration checklist

| Stage | Component | Status | Remaining work / completion evidence |
| --- | --- | --- | --- |
| 1 | Core models, settings model/validation, frame composition and processing | **Rust implemented** | Complete C# golden-output comparisons for rounding, edges and all filter combinations. |
| 2 | ADB, scrcpy and Android streaming lifecycle | **Partial** | Camera-start and Wi-Fi action job drops request cancellation; startup ADB push, camera enumeration, forwarding and Wi-Fi actions terminate a running ADB child promptly. Tests cover active/pre-canceled commands and job drops. Verify USB/Wi-Fi pairing, camera switch, disconnect/reconnect and long sessions on real Android devices. |
| 3 | FFmpeg process and decoded frame delivery | **Partial** | H.264 decode and stop/restart tests passed. Pipeline and output consumers discard frames older than 250 ms after local decode. Synthetic 10,000-frame delivery with a slow consumer passed. Long-duration camera testing remains. FFmpeg stays external. |
| 4 | Rust desktop UI and preview | **Partial** | Decoder termination clears the preview, disables virtual-camera writing and shows a restart message. The writer now uses the configured frame rate as its nominal rate. Torch and native zoom control integration is present. Verify on real devices; match remaining original UI/settings behavior and verify resize, splitter, DPI and shutdown lifecycle on Windows. |
| 5 | Shared memory protocol, writer and broker Windows service | **Rust source/build implemented** | Install and run the Rust service on Windows; validate ACL access from interactive and LocalService sessions, restart/recovery, and consumers. Preserve v2 name/layout/seqlock/triple-buffer ABI. |
| 6 | DirectShow virtual-camera COM server | **Partial** | Rust class factory, shared-memory reader and slate rendering are integrated. Port registration, `IBaseFilter`, pins/enumerators, media negotiation, streaming and teardown to Rust; pass existing diagnostics and OBS tests. Current implementation is C++. |
| 7 | Media Foundation virtual-camera COM server | **Partial** | Rust class factory, shared-memory reader and slate rendering are integrated. Port registration, activation, `IMFMediaSource`, stream/event/sample lifecycle to Rust; pass MF selftests and Windows 11 consumer tests. COM objects remain C++. |
| 8 | Installer and release packaging | **Partial** | Release packaging now builds the Rust desktop and broker. Inno Setup remains; COM servers still contain C++. No installer was built. |
| 9 | Legacy C# and C++ cleanup | **Blocked on parity** | Remove old runtime projects and outputs only after replacement tests and real-device/consumer validation pass. Keep useful C# golden tests until comparison is complete. |

## Work order

1. Finish Stage 2 and Stage 3 runtime validation and lifecycle parity.
2. Finish Stage 4 UI and preview behavior parity.
3. Complete Stage 5 Windows service runtime validation.
4. Port and validate DirectShow COM (Stage 6).
5. Port and validate Media Foundation COM (Stage 7).
6. Release packaging now uses the Rust desktop and broker. Remove superseded runtime files (Stage 9) after parity validation.

## Not migration targets

- FFmpeg, ADB and scrcpy remain external programs; Rust owns their integration,
  process lifetime and frame handling.
- Inno Setup may remain the installer technology.
- Test and diagnostic tools may remain in C++ while they validate the current
  native COM implementation. Remove them only if their replacement coverage is
  maintained.

## Current active stage

**Stages 6–7: COM migration in progress.** Rust now implements the shared-memory reader, static class factory and waiting-image rendering. The C++ adapters still implement COM camera objects and registration. Windows x64 and x86 Release builds and CTest passed. The Media Foundation in-process self-test passed. DirectShow diagnostics passed with streaming skipped.

**Stage 4: Desktop UI and preview parity.** Stage 3 synthetic slow-consumer and
FFmpeg tests passed. Physical Android and long-duration streaming validation
remain open in Stages 2 and 3. The desktop now clears the last preview when
the decoder ends and stops virtual-camera output until the user restarts.

**Stage 2: Android streaming lifecycle parity.** Source implementation exists,
and closing/dropping the UI startup and Wi-Fi action jobs now requests
cancellation. Startup ADB push, camera listing, port forwarding, and Wi-Fi
actions also poll cancellation while the child
process runs, terminate and wait for it, and join both pipe readers. Unit tests
cover pre-cancel, in-flight cancel, and UI job drops. The USB device test remains
hardware-gated and Wi-Fi pairing has not been validated. Next, exercise cancel,
stop/restart and device-switch paths on a real device before deleting any
remaining legacy implementation.

## Media Foundation registration

The Rust native library now implements Media Foundation COM registration and
unregistration. The C++ DLL forwards these exports when IDCAM_RUST_PIXELS is
enabled. Windows x64/x86 native builds passed. Registration was not executed
against the system. DirectShow and Media Foundation COM objects remain C++.
