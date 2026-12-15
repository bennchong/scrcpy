# Overview

scrcpy mirrors and controls an Android device from a computer (Linux, Windows,
macOS). It runs over `adb` (USB or TCP/IP) and needs no root and no app
installed on the device.

## Two programs

| Part | Language | Location | Runs on | Role |
|------|----------|----------|---------|------|
| **Client** (`scrcpy`) | C11, SDL3, FFmpeg | `app/` | Computer | Pushes and starts the server, receives and decodes video and audio, shows the window, captures keyboard, mouse and gamepad input and sends it to the device |
| **Server** (`scrcpy-server`) | Java (Android hidden APIs) | `server/` | Device, via `app_process` | Captures the screen, camera or a virtual display and the audio, encodes them with `MediaCodec`, streams them, and injects input events |

The client pushes the server jar to `/data/local/tmp/scrcpy-server.jar` and runs
it with
`adb shell CLASSPATH=... app_process / com.genymobile.scrcpy.Server <version> key=value...`.
The server runs as the `shell` user, which is what lets it use hidden
system APIs such as `SurfaceControl`, `InputManager.injectInputEvent` and
`DisplayManager`.

```
 ┌──────────────── computer ────────────────┐          ┌──────────── device ────────────┐
 │ scrcpy (C)                                │  adb     │ scrcpy-server (Java)           │
 │  server.c ── adb push/exec/tunnel ────────┼─────────►│  Server.main                   │
 │  demuxer ◄─ video socket ─────────────────┼──────────┤  SurfaceEncoder (MediaCodec)   │
 │  demuxer ◄─ audio socket ─────────────────┼──────────┤  AudioEncoder / AudioRaw...    │
 │  controller ─ control socket ────────────►┼──────────┤► Controller (inject events)    │
 │  receiver  ◄─ (same socket, device msgs) ─┼──────────┤  DeviceMessageSender           │
 └───────────────────────────────────────────┘          └────────────────────────────────┘
```

## Repository layout

```
app/                 C client
  src/               sources (see client.md for a module index)
  tests/             unit tests (built in debug builds, run with `meson test`)
  data/              icons, desktop files, shell completions
  deps/              scripts that build static deps (FFmpeg, SDL, libusb, adb, dav1d) for releases
  scrcpy.1           man page (keep in sync with cli.c)
  meson.build        client build (sources list, deps, tests)
server/              Android server (Gradle project, also buildable without Gradle)
  src/main/java/com/genymobile/scrcpy/...
  src/test/java/...  JUnit tests for the server
  build_without_gradle.sh
doc/                 user documentation (one file per topic), plus this folder
release/             release packaging scripts (Linux/Windows/macOS)
meson.build          top-level build (compile_app / compile_server options)
meson_options.txt    build options (v4l2, usb, vaapi, d3d11va, videotoolbox, portable, static...)
run                  helper to run a dev build: ./run <builddir> [args]
bump_version         updates version numbers across files
```

## Features and where they live

| Feature | Client | Server |
|---------|--------|--------|
| Screen mirroring | `demuxer.c` → `decoder.c` → `screen.c` (+ `texture.c`, `interop/`) | `video/ScreenCapture`, `SurfaceEncoder` |
| Camera mirroring | same as screen | `video/CameraCapture` |
| Virtual display (`--new-display`) | `screen.c` (flex display resize) | `video/NewDisplayCapture` |
| Audio | `audio_player.c`, `audio_regulator.c` | `audio/*` |
| Recording to file | `recorder.c` (packets muxed with FFmpeg, no re-encode) | – |
| V4L2 sink (Linux) | `v4l2_sink.c` | – |
| Keyboard, mouse, gamepad control | `input_manager.c` → key/mouse/gamepad processors | `control/Controller`, `UhidManager` |
| HID over USB (AOA), OTG mode | `usb/*` | – (no server in OTG mode) |
| Clipboard sync | `input_manager.c`, `receiver.c` | `control/Controller`, `wrappers/ClipboardManager` |
| File drop (APK install, push) | `file_pusher.c` | `TYPE_SCAN_FILE` handling |
| Hardware decoding (VA-API, D3D11VA, VideoToolbox) | `hwdec.c`, `interop/*` | – |
| **Automation: click recording** | `automation/action_recorder.c` | – (see [automation.md](automation.md)) |

## Code conventions (client)

- Everything is prefixed `sc_` (types `struct sc_xxx`, functions `sc_xxx_verb`).
- Components have `init` / `start` / `stop` / `join` / `destroy` lifecycles.
  `scrcpy.c` tracks a `xxx_initialized` / `xxx_started` boolean for each one and
  tears them down in reverse order at the `end:` label.
- Polymorphism uses "traits": a struct of function pointers (`ops`) embedded in
  the implementing struct. The implementation recovers its own struct with
  `container_of` (the `DOWNCAST` macro). See `app/src/trait/`.
- Only the main thread touches SDL video/window APIs. Other threads push custom
  SDL events (`events.h`) or use `sc_run_on_main_thread()`.
- Logging: `LOGV/LOGD/LOGI/LOGW/LOGE`, `LOG_OOM()` (`util/log.h`).
- 4-space indentation, 80 columns, `//` comments.
