# Automation: design notes

User documentation: [`doc/automation.md`](../automation.md).

The goal is to automate device scenarios:

1. **Recording** (`--automation-record`): capture the user's clicks, each with
   a screenshot of the expected result page.
2. **Replay with screenshot verification** (`--automation-play`): inject the
   recorded gestures and check that the screen matches the screenshots.
3. **Automation panel** (`--automation[=dir]`, also shown with the two options
   above when there is a window): a GUI on the right of the device screen to
   start, pause and stop recordings and replays, pick a recording, and follow
   the progress and the result of each check.

## Files

| File | Role |
|------|------|
| `app/src/automation/action.[ch]` | Pure logic: `struct sc_automation_action`, gesture classification, screenshot naming, JSON serialization. No SDL or FFmpeg dependency, unit-tested by `app/tests/test_automation.c`. |
| `app/src/automation/screenshot.[ch]` | `AVFrame` → RGB24 `SDL_Surface` (`sc_screenshot_frame_to_rgb`) → image file, and image file → RGB24 surface (`sc_screenshot_load`, which decodes PNG with libavcodec or BMP with `SDL_LoadBMP`). Downloads hardware frames if needed (`av_hwframe_transfer_data`). YUV420P, YUVJ420P and NV12 are packed and converted to RGB24 with `SDL_ConvertPixelsAndColorspace`, using the frame's color space through `sc_interop_to_sdl_color_space()`. Encodes PNG with libavcodec's PNG encoder if available, else BMP with `SDL_SaveBMP`. Writes through `SDL_IOFromFile`, which accepts UTF-8 paths on Windows. |
| `app/src/automation/action_recorder.[ch]` | `struct sc_action_recorder`: a frame sink, the gesture state machine, the settle timer and the writer thread (`scrcpy-autorec`). |
| `app/src/automation/json.[ch]` | Minimal JSON parser (tree of `struct sc_json_value`, max depth 64, locale-independent number parsing, UTF-8 output for `\u` escapes, rejects lone surrogates and U+0000) and `sc_json_append_string()`, the string escaper shared by the writers. Avoids a new dependency. |
| `app/src/automation/script.[ch]` | Pure logic for replay. `sc_automation_script_parse()` turns `script.json` into `struct sc_automation_script` with strict validation (version, types, ranges, safe screenshot file names). It also has position scaling and swipe interpolation, the minimal verify delay, the check and report structs, and `sc_automation_report_to_json()`. |
| `app/src/automation/compare.[ch]` | Pure logic for comparing images: block-based comparison of RGB24 images with resolution scaling, and rendering of the diff image. |
| `app/src/automation/file.[ch]` | `sc_automation_write_file()` (writes `<name>.tmp` and then calls `SDL_RenamePath`) and `sc_automation_file_exists()`, shared by the recorder and the player. |
| `app/src/automation/action_player.[ch]` | `struct sc_action_player`: a frame sink keeping the latest frame, and the replay thread (`scrcpy-autoplay`). Reports its progress through callbacks (`on_action`, `on_check`, `on_ended`). |
| `app/src/automation/automation.[ch]` | `struct sc_automation`: the controller that owns the recorder and the player (created and destroyed on demand), the only automation frame sink of the decoder, the list of recordings of the workspace, and the state shown by the panel. |
| `app/src/automation/panel_layout.[ch]` | Pure geometry of the panel: width, text scale, element rectangles, hit testing. Unit-tested. |
| `app/src/automation/panel.[ch]` | Drawing of the panel with the SDL renderer (rectangles, `SDL_RenderGeometry` icons, `SDL_RenderDebugText` text) and its mouse handling (click, hover, wheel). |

Integration points:

| Where | What |
|-------|------|
| `cli.c` | `--automation-record=dir`, `--automation-settle-delay=ms`, validation (needs control, video playback, display source, SDK mouse, no OTG; forces `hwdec` off in auto mode), `MOD+a` in the shortcuts help. `--automation-play=dir`, `--automation-report=dir`, `--automation-match-threshold=percent`, `--automation-verify-timeout=ms`, validation (needs control, video, display source, no OTG, not with recording; the dependent options need `--automation-play`; forces `hwdec` off). `--automation-play` keeps video enabled with `--no-window`/`--no-playback`. |
| `options.[ch]` | `automation_record_dir`, `automation_settle_delay` (default 1000 ms), `automation_play_dir`, `automation_report_dir`, `automation_match_threshold` (0..1, default 0.995), `automation_verify_timeout` (default 5000 ms) |
| `cli.c` (panel) | `--automation[=dir]` (optional argument): `automation_gui`, `automation_dir`. With a window, `--automation`, `--automation-record` and `--automation-play` show the panel; it requires control, video playback, display source, SDK mouse and no OTG. The settle delay is accepted with the panel, the replay options with the panel or a headless replay. |
| `events.h` | `SC_EVENT_AUTOMATION_UPDATED` (coalesced: redraw the panel), `SC_EVENT_AUTOMATION_RECORDER_ENDED` and `SC_EVENT_AUTOMATION_PLAYER_ENDED` (join and release the session). `event_loop()` passes them to `sc_automation_handle_event()`, which returns an exit code only for a headless replay, then redraws the screen. |
| `screen.[ch]` (panel) | The window is the device screen area plus the panel (`sc_automation_panel_get_width()`, which depends on the pixel density). `sc_screen_get_window_size()` returns the device area and `sc_screen_set_window_size()` adds the panel, so all the existing sizing code (optimal size, resize to fit, display bounds, flex display requests) works on the device area. The aspect ratio lock is disabled with the panel. `sc_screen_render()` draws the panel after the frame. `sc_screen_handle_panel_event()` routes the mouse events: over the panel they go to the panel (unless a button was pressed on the device screen, tracked by `device_buttons`), and during a replay the device screen ignores the mouse. |
| `screen.[ch]` → `input_manager.[ch]` | `automation` pointer passed through the params. In `sc_input_manager_process_mouse_button()`, plain left-button events (not the Ctrl/Shift virtual finger, not relative mode) call `on_press` / `on_release` **before** the event is injected. `MOD+a` toggles pause. |
| `scrcpy.c` | `sc_automation_init()` runs **before `sc_server_start()`**: it creates the recorder (which refuses an existing recording) or the player (which loads and validates the script and checks that the screenshots exist) requested on the command line, so errors are reported without touching the device. `sc_automation_start(a, controller)` starts them once the controller exists. The video decoder is created when there is automation even without playback (`--no-window`), and the automation frame sink is added **directly to the video decoder** (not behind `--video-buffer`, so it sees the current device screen). On exit, `sc_automation_stop()` runs first, while frames still flow (the recorder may wait for the last expected result, the player must stop injecting before the controller stops). If a replay was requested with `--automation-play` and the last replay did not pass, a `SCRCPY_EXIT_SUCCESS` (quit, time limit) is changed to `_FAILURE`. It is destroyed after the decoder and the screen. |
| `trait/frame_source.h` | `SC_FRAME_SOURCE_MAX_SINKS` raised from 2 to 3 (screen or regulator, v4l2, automation) |
| `app/deps/ffmpeg.sh` | `--enable-encoder=png` for the release builds |

## Automation controller (`sc_automation`)

```
decoder thread ──push(frame)──► a->last_frame (av_frame_ref) ──► current sink (recorder or player), under sink_mutex

main thread (panel, input manager, event loop)
  Record   → new dir <workspace>/rec-YYYYMMDD-HHMMSS → create recorder → start → attach its sink
  Play     → report dir (--automation-report, or <recording>/report cleaned) → create player → start → attach
  Stop     → sc_action_recorder_stop / sc_action_player_stop (asynchronous: state STOPPING_*)
  SC_EVENT_AUTOMATION_*_ENDED → join, detach, destroy, state IDLE, refresh the list of recordings

recorder / player threads (callbacks)
  on_action / on_check → push a row into a->shared.rows (under a->mutex) → SC_EVENT_AUTOMATION_UPDATED
  on_ended             → SC_EVENT_AUTOMATION_RECORDER_ENDED / _PLAYER_ENDED
```

Design choices:

- **One frame sink, many sessions.** A frame source cannot get new sinks
  once the decoder is running, so `sc_automation` is the only automation sink,
  and forwards the frames to the session in progress. It keeps the latest
  frame and pushes it to a new session when attaching it: the device only
  sends a frame when its screen changes, so without this a recording started
  on a static screen would have no "before" screenshot.
- **Never block the UI.** Stopping a recording may take up to the settle delay
  (the last expected result). The stop is asynchronous: the recorder thread
  posts an event when it is done, and the main thread then joins it (which
  returns immediately). Only the exit path joins synchronously.
- **Lock order** is `sink_mutex` → recorder/player mutex (the decoder thread
  pushes under `sink_mutex`). The callbacks lock only `a->mutex`, and are never
  called with the recorder or player mutex held.
- **Coalesced updates.** `update_pending` makes sure there is at most one
  `SC_EVENT_AUTOMATION_UPDATED` in the queue, whatever the check rate.
- **Recordings list.** Subdirectories of the workspace containing a
  `script.json`, most recent first (names start with the date), plus the
  directories given on the command line. Refreshed on start, after a
  recording, and when the window gets the focus.

## Panel (`panel.c`, `panel_layout.c`)

- No new dependency: the text uses `SDL_RenderDebugText()` (8×8 bitmap font,
  SDL ≥ 3.2), drawn with an integer render scale (`round(1.5 × density)`) to
  stay sharp. The panel is 24 characters wide, so its width in pixels follows
  the scale.
- Layout (top to bottom): title, 2×2 buttons (Record, Play, Pause/Resume,
  Stop), status (3 lines: state, details, current recording), recordings list
  (up to 5 rows, wheel to scroll), results list (fills the rest, shows the last
  rows, wheel to scroll back).
- Buttons are enabled according to the state (for example Play only when idle
  with a selected recording). The button of the running mode is outlined.
- The panel state that only the main thread uses (hover, scroll offsets) is in
  `a->panel`. The rows written by the worker threads are copied under the
  mutex before drawing.

## Recorder data flow and threading

```
sc_automation ──push(frame)──► ar->frame (latest frame, av_frame_ref, under mutex)

main thread (input manager)
  on_press:   [pending action?] → snapshot latest frame as its expected result → queue job
              [first action since start/resume?] → snapshot latest frame as NNN_before → queue job
  on_release: build action (classify tap/long_press/swipe) → pending, deadline = now + settle_delay

scrcpy-autorec thread (loop under mutex)
  queue not empty  → pop job, unlock, convert+encode+write image, append action, rewrite script.json
  pending          → if deadline passed: snapshot latest frame → queue job; else cond_timedwait(deadline)
  stopped          → exit (only once the queue is empty and nothing is pending)
```

Design choices:

- **Snapshot the frame by reference, encode later.** Taking a frame is just an
  `av_frame_clone()` (a refcount) under the mutex. That makes it deterministic:
  the frame captured "on press" is exactly the frame shown before the new touch
  is sent. The expensive conversion runs on the recorder thread.
- **Software frames.** Hardware decoding is disabled while recording, following
  the precedent of the V4L2 sink. Holding extra references to hardware surfaces
  could starve the decoder's surface pool, and downloads from D3D11 or
  VideoToolbox textures shared with the renderer are platform-specific. The
  screenshot code still handles hardware frames defensively.
- **script.json is always valid.** It is rewritten after each action, by
  writing `script.json.tmp` and then calling `SDL_RenamePath`.
- **Frame coordinates.** Actions use the same `sc_position` coordinates as the
  control protocol (point + frame size), so a replay can send them back as-is
  in `INJECT_TOUCH_EVENT` messages.

## Gesture classification (`sc_automation_classify_gesture`)

- swipe if the distance between press and release is more than
  `max(8 px, 2% × min(width, height))`
- otherwise long press if it lasted ≥ 500 ms
- otherwise tap

The constants are in `action.h`. Intermediate motion points are not recorded
(only start, end and duration).

## Replay (`sc_action_player`)

```
sc_automation ──push(frame)──► ap->frame (av_frame_ref), ++frame_serial, cond_signal

scrcpy-autoplay thread
  wait for the first frame
  for each action:
    [precondition_screenshot] check(min_delay = 0)
    gesture: DOWN(start) ─ MOVE every 16 ms (swipe, interpolated) ─ MOVE(end) ─ wait duration ─ UP(end)
    [expected_screenshot]     check(min_delay = min_verify_delay(i))
    [no expected screenshot]  wait min_verify_delay(i)
    stop at the first non-passed check
  write report.json, push SC_EVENT_AUTOMATION_REPLAY_PASSED/FAILED (no event if interrupted)

check(screenshot, min_delay):
  load screenshot → RGB24; wait min_delay
  loop: wait for a frame newer than the last one compared (or deadline = start + max(timeout, min_delay))
        convert → RGB24, compare; similarity ≥ threshold → PASSED
  timeout → FAILED (save <base>_actual and <base>_diff in the report dir)
```

Design choices:

- **Positions are scaled to the current frame size.** The server's
  `PositionMapper` drops touch events whose `screen_size` is not the current
  video size, so the recorded `screen_size` cannot be sent as is. The player
  scales `start`/`end` from the recorded size to the size of the latest frame
  (`sc_automation_scale_point`: round to nearest, then clamp).
- **Jitter** (`--automation-jitter=px`, 0 by default): after scaling, the
  player offsets each gesture by a random amount in `[-px, px]` on each axis
  (`sc_rand`, owned by the player thread), clamped to the screen
  (`sc_automation_offset_point`). Taps and long presses use one offset for
  press and release (so they are not classified as swipes); a swipe gets two.
- **Touch events**: `SC_POINTER_ID_GENERIC_FINGER`, pressure 1 (0 on UP), no
  buttons, like a click from the input manager. UP is always sent, even if an
  earlier message failed, so a finger is never left pressed on the device.
  Only the replay thread injects (the user's clicks are injected too, which
  interferes: documented).
- **Minimal verify delay.** `sc_automation_script_min_verify_delay(i)` is
  `min(settle_delay, gap until the next press)`, so a match cannot happen on
  the frame before the action took effect. It is never longer than during
  recording. After that delay, every new frame is compared (polling on
  `frame_serial`), so a fast device passes quickly and a slow device has the
  whole timeout.
- **Block comparison** (`compare.c`): the expected image is split into 16×16
  blocks, each mapped to the corresponding area of the actual image, which
  handles another resolution with the same aspect ratio. A block matches if
  the difference of the block's mean is ≤ 24 for every channel. Block means are
  robust to compression noise and anti-aliasing, and simpler to reason about
  than a perceptual metric. A different aspect ratio (> 2%) is reported as
  "not comparable" (similarity 0).
- **Strict script parsing.** Screenshot names must be plain file names (no
  path separator, no leading dot), so that a script cannot read or overwrite
  files outside its directory and the report directory.
- **Report**: `report.json` is generated by `sc_automation_report_to_json()`
  (pure function, unit-tested), with percentages formatted as integers to
  stay locale-independent.

Testing: `app/tests/test_automation.c` covers the parser, the script
validation, scaling and interpolation, the minimal verify delay, the
comparison and the report. The player was also tested end-to-end (outside the
repository) against a real `sc_controller` over a socketpair, with a fake
device that decodes the touch messages and pushes synthetic frames.

Testing the panel: besides the unit tests of `panel_layout.c`, the panel was
tested end-to-end (outside the repository) with the real `sc_screen`, input
manager and automation controller on the SDL `offscreen` video driver, linked
against an ASan/UBSan build: a fake device decodes the touch messages from a
real `sc_controller` and pushes a new "page" after each gesture, while a
scenario thread clicks on the panel buttons and on the device screen with
synthetic SDL mouse events (record, pause, stop, replay passed, replay failed,
replay stopped), and reads back the rendered window.

## Ideas for the next steps

1. **Ignore regions** (status bar clock, notifications) in the script, used by
   the comparison mask.
2. Record more action types: key events and text, mouse bindings
   (BACK/HOME/APP_SWITCH), scroll, `--start-app`. Record intermediate swipe
   positions to replay flings faithfully.
3. A "checkpoint" shortcut to add an explicit assertion screenshot without an
   action.
4. A "continue on failure" mode, and a JUnit XML report for CI.
5. In the panel: show the expected screenshot and the diff of a failed check
   over the device screen when clicking on its row; rename and delete
   recordings; a scalable font.
