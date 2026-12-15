# Automation: design notes

User documentation: [`doc/automation.md`](../automation.md).

The goal is to automate device scenarios. **Step 1 (implemented)** is
recording: capture the user's clicks, each with a screenshot of the expected
result page. Later steps (not implemented yet) are replay and verification.

## Files

| File | Role |
|------|------|
| `app/src/automation/action.[ch]` | Pure logic: `struct sc_automation_action`, gesture classification, screenshot naming, JSON serialization. No SDL or FFmpeg dependency, unit-tested by `app/tests/test_automation.c`. |
| `app/src/automation/screenshot.[ch]` | `AVFrame` → image file. Downloads hardware frames if needed (`av_hwframe_transfer_data`). YUV420P, YUVJ420P and NV12 are packed and converted to RGB24 with `SDL_ConvertPixelsAndColorspace`, using the frame's color space through `sc_interop_to_sdl_color_space()`. Encodes PNG with libavcodec's PNG encoder if available, else BMP with `SDL_SaveBMP`. Writes through `SDL_IOFromFile`, which accepts UTF-8 paths on Windows. |
| `app/src/automation/action_recorder.[ch]` | `struct sc_action_recorder`: a frame sink, the gesture state machine, the settle timer and the writer thread (`scrcpy-autorec`). |

Integration points:

| Where | What |
|-------|------|
| `cli.c` | `--automation-record=dir`, `--automation-settle-delay=ms`, validation (needs control, video playback, display source, SDK mouse, no OTG; forces `hwdec` off in auto mode), `MOD+a` in the shortcuts help |
| `options.[ch]` | `automation_record_dir`, `automation_settle_delay` (default 1000 ms) |
| `scrcpy.c` | Init and start before the screen. Its frame sink is added **directly to the video decoder** (not behind `--video-buffer`, so it sees the current device screen). On exit it is stopped and joined first, while frames still flow, and destroyed after the decoder is destroyed. |
| `screen.[ch]` → `input_manager.[ch]` | `ar` pointer passed through the params. In `sc_input_manager_process_mouse_button()`, plain left-button events (not the Ctrl/Shift virtual finger, not relative mode) call `on_press` / `on_release` **before** the event is injected. `MOD+a` toggles pause. |
| `trait/frame_source.h` | `SC_FRAME_SOURCE_MAX_SINKS` raised from 2 to 3 (screen or regulator, v4l2, action recorder) |
| `app/deps/ffmpeg.sh` | `--enable-encoder=png` for the release builds |

## Data flow and threading

```
decoder thread ──push(frame)──► ar->frame (latest frame, av_frame_ref, under mutex)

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

## Ideas for the next steps

1. **Replay** (`--automation-play=dir`): for each action, wait `time_ms` (or
   wait until the screen matches the precondition), then inject DOWN, MOVE
   (interpolated over `duration_ms` for swipes) and UP via
   `SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT` with `SC_POINTER_ID_GENERIC_FINGER`,
   rescaling positions if the frame size differs.
2. **Verify**: after `settle_delay_ms`, compare the current frame with
   `expected_screenshot`, using a perceptual or per-pixel tolerance, optional
   ignore regions (status bar clock, notifications) and a retry window. Report
   pass or fail per action.
3. Record more action types: key events and text, mouse bindings
   (BACK/HOME/APP_SWITCH), scroll, `--start-app`.
4. A "checkpoint" shortcut to add an explicit assertion screenshot without an
   action.
