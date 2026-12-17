# Client (`app/`)

## Startup sequence

1. `main.c`: `main_scrcpy()` sets up logging and parses the CLI
   (`cli.c: scrcpy_init_from_argv()`) into `struct scrcpy_options`
   (`options.h`, defaults in `options.c`). It then calls `scrcpy()`, or
   `scrcpy_otg()` for `--otg` (HID over USB, with no server and no video).
2. `scrcpy.c: scrcpy()` is the orchestrator. It owns a big `struct scrcpy` that
   holds every component, and initializes them in order:
   - `sc_server_init/start` (`server.c`): this runs on its own thread. It selects
     the adb device, pushes the server, opens the tunnel (`adb reverse` by
     default, `adb forward` as fallback or with `--force-adb-forward`), executes
     the server and accepts the sockets. It reports back with
     `SC_EVENT_SERVER_CONNECTED` or `SC_EVENT_SERVER_CONNECTION_FAILED`.
     `await_for_server()` blocks the main thread until then.
   - `sc_file_pusher` handles drag & drop (`adb install` / `adb push`).
   - The `sc_demuxer`s (video, audio) read the sockets.
   - `sc_recorder` (`--record`) is a packet sink.
   - `sc_controller` sends control messages and owns `sc_receiver` for device
     messages.
   - The input processors are chosen by `--keyboard`, `--mouse` and `--gamepad`:
     SDK (Android injection through the server), UHID (virtual HID device
     created through the server), or AOA (HID over USB with libusb).
   - `sc_screen` holds the SDL window, the renderer, the texture and an
     `sc_input_manager`.
   - `sc_hwdec` and `sc_decoder` (video, audio) handle decoding.
   - `sc_video_regulator` (`--video-buffer`), `sc_audio_player`, and
     `sc_v4l2_sink`.
   - `sc_automation` (`--automation`, `--automation-record`,
     `--automation-play`) is the automation frame sink. It owns the
     `sc_action_recorder` and `sc_action_player` sessions, and the panel drawn
     by `sc_screen` on the right of the device screen. It is initialized before
     `sc_server_start()` (to validate the command line directories), and
     started once the controller exists.
   - The demuxers are started last. Optional extras follow: turn the screen off,
     `sc_timeout` (`--time-limit`), and `--start-app`.
3. `event_loop()` runs `SDL_WaitEvent` on the main thread and dispatches to
   `sc_screen_handle_event()` until quit or an error event.
4. Teardown happens in reverse at the `end:` label, using the `*_initialized`
   and `*_started` flags.

## Data pipelines (traits)

Producers and consumers are connected through traits in `app/src/trait/`:

- `sc_packet_source` → `sc_packet_sink` (`open`, `close`, `push`,
  `push_session`). The demuxer is a packet source. Its sinks are the decoder,
  the recorder, and the packet merger used internally.
- `sc_frame_source` → `sc_frame_sink` (`open`, `close`, `push`,
  `push_session`, `apply_backpressure`). The decoder is a frame source. Its
  sinks are the screen, the video regulator, the audio player, the v4l2 sink
  and the action recorder. **A source accepts at most
  `SC_FRAME_SOURCE_MAX_SINKS` (currently 3) sinks.**

Video path (default):

```
socket ─► sc_demuxer ─► sc_decoder ─┬─► [sc_video_regulator] ─► sc_screen (frame_buffer ─► SC_EVENT_NEW_FRAME ─► texture)
            │                       ├─► [sc_v4l2_sink / regulator]
            └─► [sc_recorder]       └─► [sc_automation ─► recorder | player]
```

Frame sinks are called from the **decoder thread**. `sc_screen` stores the
latest frame in an `sc_frame_buffer` (a single pending frame, newest wins), then
posts `SC_EVENT_NEW_FRAME`. The main thread consumes the frame and uploads it to
the texture through an `sc_interop` (software, VA-API, D3D11VA or
VideoToolbox).

Audio path: `demuxer ─► decoder ─► sc_audio_player` (SDL audio stream), with
`sc_audio_regulator` adapting the buffering by resampling (libswresample).

## Input path

```
SDL event (main thread)
  └─► sc_screen_handle_event ─┬─► automation panel (mouse over the panel; device mouse ignored while replaying)
                              └─► sc_input_manager_handle_event (input_manager.c)
        ├─ shortcuts (MOD = --shortcut-mod, default lalt/lsuper) handled locally
        ├─ keys      ─► sc_key_processor   (keyboard_sdk | keyboard_uhid | keyboard_aoa)
        ├─ mouse     ─► sc_mouse_processor (mouse_sdk | mouse_uhid | mouse_aoa)
        │               + sc_automation hooks (recording of left-click gestures)
        └─ gamepad   ─► sc_gamepad_processor (gamepad_uhid | gamepad_aoa)
```

- Window coordinates are converted to **device frame coordinates** by
  `sc_screen_convert_window_to_frame_coords()`. The result is an `sc_position`,
  which is a point plus the frame size (`coords.h`). The server rescales it if
  the device size has changed in the meantime.
- `mouse_sdk.c` turns mouse events into `SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT`
  and `INJECT_SCROLL_EVENT`. A left click is a touch with pointer id
  `SC_POINTER_ID_MOUSE` (or `GENERIC_FINGER` while Ctrl/Shift pinch emulation
  is active).
- Mouse bindings (`--mouse-bind`) map right, middle, 4th and 5th clicks to
  BACK, HOME, APP_SWITCH, the notification panel, and so on.
- `sc_controller_push_msg()` is thread-safe. It enqueues the message for the
  controller thread, which serializes it (`control_msg.c`) and writes it to the
  control socket.

## Threads

| Thread | Component | Purpose |
|--------|-----------|---------|
| main | SDL event loop | window, render, input, shortcuts |
| `scrcpy-server` | `server.c` | adb setup, connection, then waits for server termination |
| `scrcpy-demuxer` (×2) | `demuxer.c` | blocking socket reads, packet parsing |
| `scrcpy-vid-dec`, `scrcpy-aud-dec` | `decoder.c` | FFmpeg decode, pushes frames to sinks |
| `scrcpy-ctl` | `controller.c` | sends control messages |
| `scrcpy-receiver` | `receiver.c` | reads device messages (clipboard, ack, uhid output) |
| `scrcpy-recorder` | `recorder.c` | muxes packets to file |
| `scrcpy-file` | `file_pusher.c` | runs adb install/push |
| `scrcpy-vruf` | `video_regulator.c` | video buffering |
| `scrcpy-v4l2` | `v4l2_sink.c` | encode + write to v4l2 loopback |
| `scrcpy-autorec` | `automation/action_recorder.c` | settle timer + screenshot encoding + script writing |
| `scrcpy-autoplay` | `automation/action_player.c` | gesture injection (via the controller) + screenshot comparison + report |
| `scrcpy-timeout`, `scrcpy-fps`, `scrcpy-dis`, `scrcpy-aoa` | misc | time limit, fps counter, disconnected icon, AOA HID |

Synchronization uses the wrappers in `util/thread.h` (`sc_mutex`, `sc_cond`,
`sc_cond_timedwait` with an `sc_tick` deadline). Time is handled as
`sc_tick` microseconds (`util/tick.h`).

## Module index (`app/src`)

| Module | Role |
|--------|------|
| `main.c`, `scrcpy.c` | entry point, orchestration, event loop |
| `cli.c` / `options.[ch]` | CLI definitions (`options[]` table → help text), parsing, validation of option combinations, shortcuts help |
| `server.c` | push/exec server, tunnels, socket connection, device info |
| `adb/` | adb command wrappers, `adb devices` parser, tunnel setup |
| `demuxer.c` | reads the 12-byte headers and packets from a socket (see protocol.md) |
| `packet_merger.c` | prepends config packets (SPS/PPS) to the next frame |
| `decoder.c` | FFmpeg decoding; frame source; hw fallback to software |
| `hwdec.c`, `interop/` | hardware decoder device setup and zero-copy upload to SDL textures |
| `screen.c`, `texture.c`, `opengl.c`, `egl.c` | window management, rendering, orientation, resize, pause, disconnection overlay |
| `input_manager.c` | SDL input → shortcuts or scrcpy input events → processors |
| `input_events.h` | scrcpy input event structs (frame coordinates) |
| `keyboard_sdk.c`, `mouse_sdk.c` | processors that inject through Android APIs on the server |
| `uhid/` | processors that create virtual HID devices through the server (UHID) |
| `hid/` | HID report descriptors and event builders (keyboard, mouse, gamepad) |
| `usb/` | libusb, AOA HID, OTG mode (`scrcpy_otg.c`) |
| `controller.c`, `control_msg.c` | control queue and thread; message serialization |
| `receiver.c`, `device_msg.c` | device → client messages (clipboard, ack, uhid output) |
| `recorder.c` | mp4/mkv/... recording, without re-encoding |
| `audio_player.c`, `audio_regulator.c` | SDL audio output with drift compensation |
| `video_regulator.c` | `--video-buffer` |
| `v4l2_sink.c` | `--v4l2-sink` (Linux) |
| `file_pusher.c` | drag & drop APK install and file push |
| `fps_counter.c`, `icon.c`, `disconnect.c`, `mouse_capture.c` | UI helpers |
| `automation/action_recorder.c` | **automation: records click gestures and expected-result screenshots** |
| `automation/action_player.c` | **automation: replays a recording and verifies the screenshots** |
| `automation/automation.c`, `panel.c` | **automation: controller (sessions, recordings list) and the GUI panel next to the device screen** |
| `automation/action.c`, `script.c`, `compare.c`, `json.c`, `panel_layout.c` | automation pure logic (unit-tested): actions, script parsing, image comparison, JSON, panel geometry |
| `util/` | strings, string buffer, vectors and deques (macros), threads, net, process, logs, timeouts, env, files |
| `sys/unix`, `sys/win` | platform-specific process and file helpers |
| `trait/` | the source/sink/processor interfaces |

## Adding a CLI option (checklist)

1. Add an `OPT_XXX` enum value and an entry in the `options[]` table in
   `cli.c`. The help text is generated from that table.
2. Handle it in `parse_args_with_getopt()`. Validate cross-option constraints
   near the end of that function.
3. Add the field to `struct scrcpy_options` (`options.h`) and its default
   (`options.c`).
4. Document it in `app/scrcpy.1`, the shell completions
   (`app/data/bash-completion/scrcpy`, `app/data/zsh-completion/_scrcpy`), and
   the relevant `doc/*.md`.
5. Wire it in `scrcpy.c`.
