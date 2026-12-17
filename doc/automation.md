# Automation

scrcpy can record what you do in its window, then replay it and check that the
device reaches the same screens.

Each recorded action comes with a screenshot of the **expected result page**:
what the device screen looked like once the action had taken effect. On
replay, scrcpy injects the same gestures and compares the device screen with
these screenshots.

Recording and replay are controlled from the **automation panel**, shown on
the right of the device screen in the scrcpy window:

```bash
scrcpy --automation
```

```
┌────────────────────────┬─────────────────────────┐
│                        │ AUTOMATION              │
│                        │ [● Record ] [▶ Play  ]  │
│                        │ [❚❚ Pause ] [■ Stop  ]  │
│                        │ ● REPLAYING             │
│     device screen      │ action 2/3              │
│                        │ rec-20261217-101530     │
│                        │ RECORDINGS            2 │
│                        │ rec-20261217-101530     │
│                        │ rec-20261216-093012     │
│                        │ CHECKS                2 │
│                        │   1 pre   ok    100.0%  │
│                        │   1 tap   ok     99.8%  │
└────────────────────────┴─────────────────────────┘
```

A recording or a replay can also be started directly from the command line:

```bash
scrcpy --automation-record=my_scenario/   # record clicks
scrcpy --automation-play=my_scenario/     # replay and verify
```


## Automation panel

```bash
scrcpy --automation                # recordings in the current directory
scrcpy --automation=my_scenarios/  # recordings in my_scenarios/
```

 - **Record** starts a new recording, in a new directory named after the
   current date (for example `rec-20261217-101530/`). Then click on the device
   screen: each gesture is listed under _ACTIONS_.
 - **Pause** / **Resume** pauses the recording (also <kbd>MOD</kbd>+<kbd>a</kbd>).
 - **Stop** ends the recording (or the replay). The new recording is added to
   the list and selected.
 - **RECORDINGS** lists the recordings of the directory (most recent first):
   click on one to select it, scroll with the mouse wheel if the list is long.
 - **Play** replays the selected recording (a double-click on a recording does
   the same). The result of each check is listed under _CHECKS_ as it happens,
   with its similarity: `ok` (green), `FAIL` (red) or `ERR` (orange, the
   screenshot could not be read).

The status shows what is going on (`RECORDING`, `PAUSED`, `REPLAYING`) and the
outcome of the last session (`RECORDED`, `PASSED`, `FAILED` with the failing
action, or `STOPPED`).

While replaying, mouse input on the device screen is ignored, so that it does
not interfere with the replay.

Each replay from the panel writes its [report](#report) to the `report/`
subdirectory of the recording (replaced on each replay), unless
`--automation-report` is given.

The recordings created with `--automation-record=dir` or replayed with
`--automation-play=dir` are also listed, even if they are in another directory.
The list is refreshed when the window gets the focus.

The options described below (`--automation-settle-delay`,
`--automation-match-threshold`, `--automation-verify-timeout`,
`--automation-jitter` and `--automation-report`) also apply to the recordings and replays started from
the panel.


## Record clicks

Click **Record** in the panel, or start recording immediately:

```bash
scrcpy --automation-record=my_scenario/
```

Then use the device normally with the mouse. Every left-click gesture is
recorded:

| Gesture | Recorded as |
|---------|-------------|
| Click | `tap` |
| Click held for 500 ms or more without moving | `long_press` |
| Click and move (more than 2% of the screen's smaller dimension) | `swipe` |

When you click **Stop** (or close scrcpy), the recording is complete. If the
last action was less than a settle delay ago, scrcpy first waits for its
expected result to be captured.

The directory is created if needed. If it already contains a recording, scrcpy
refuses to start, so that nothing is overwritten.

The following are _not_ recorded: keyboard input, scrolling, mouse bindings
(right-click for `BACK`, middle-click for `HOME`, and so on), pinch-to-zoom
and tilt simulations (<kbd>Ctrl</kbd>/<kbd>Shift</kbd>+click), and clicks
outside the device screen (on the black borders).


### Expected result page

The screenshot is taken after a delay that gives the UI time to settle
(animations, page loads). The default delay is 1 second:

```bash
scrcpy --automation-record=my_scenario/ --automation-settle-delay=2000  # 2 seconds
```

If you start the next action before the delay is over, the expected result of
the previous action is captured immediately, just before the new action is
injected. The screen at that moment is, by definition, the result of the
previous action.

The first action of a recording (and the first action after resuming, see
below) also gets a `precondition_screenshot`: the screen just before the
action. A replay can use it to check that it starts from the right state.


### Pause and resume

Click **Pause** or press <kbd>MOD</kbd>+<kbd>a</kbd> to pause recording. For example, you can
navigate to the starting point of the next part of the scenario without
recording it. Press <kbd>MOD</kbd>+<kbd>a</kbd> again to resume.


## Output format

```
my_scenario/
├── script.json
├── 001_before.png        # screen before action 1 (precondition)
├── 001_tap.png           # expected result of action 1
├── 002_swipe.png
└── 003_long_press.png
```

`script.json` is rewritten after each action, so it is valid even if scrcpy is
killed:

```json
{
  "version": 1,
  "settle_delay_ms": 1000,
  "actions": [
    {
      "index": 1,
      "type": "tap",
      "time_ms": 0,
      "duration_ms": 85,
      "screen_size": {"width": 1080, "height": 2400},
      "start": {"x": 540, "y": 1200},
      "end": {"x": 540, "y": 1200},
      "precondition_screenshot": "001_before.png",
      "expected_screenshot": "001_tap.png"
    },
    {
      "index": 2,
      "type": "swipe",
      "time_ms": 2500,
      "duration_ms": 300,
      "screen_size": {"width": 1080, "height": 2400},
      "start": {"x": 540, "y": 2000},
      "end": {"x": 540, "y": 600},
      "expected_screenshot": "002_swipe.png"
    }
  ]
}
```

| Field | Meaning |
|-------|---------|
| `index` | 1-based action number (matches the screenshot prefix) |
| `type` | `tap`, `long_press` or `swipe` |
| `time_ms` | time of the press, relative to the first action |
| `duration_ms` | time between press and release |
| `screen_size` | size of the video frame the positions refer to |
| `start`, `end` | press and release positions, in video frame pixels |
| `precondition_screenshot` | _(optional)_ screen before the action |
| `expected_screenshot` | expected result page, or `null` if no video frame was available |

Positions are expressed in **video frame coordinates**, not in window
coordinates, so a recording does not depend on the size of the scrcpy window.
If the video is downscaled (`--max-size`), scale the positions by
`device size / screen_size` to get device pixels (with `--max-size`, the
screenshots have the same resolution as `screen_size`).

Screenshots are saved as PNG. If the FFmpeg library in use has no PNG encoder
(some minimal builds), they are saved as BMP instead, and `script.json`
references the `.bmp` files.


## Replay

Select a recording in the panel and click **Play**, or start the replay
immediately:

```bash
scrcpy --automation-play=my_scenario/
```

scrcpy waits for the first video frame, then for each action of `script.json`:

 1. If the action has a `precondition_screenshot`, it waits until the screen
    matches it.
 2. It injects the gesture: press at `start`, then for a swipe, moves
    interpolated from `start` to `end` over `duration_ms`, and release at
    `end`. A tap or long press is held for its recorded `duration_ms`.
 3. It waits until the screen matches the `expected_screenshot`.

The replay stops at the first check that fails.

With a window, the result is shown in the panel and scrcpy keeps running, so
that you can inspect the device, replay again or record something else.

To replay without a window (for example in a CI job), add `--no-window`. Then
scrcpy exits as soon as the replay is complete:

```bash
scrcpy --automation-play=my_scenario/ --no-window --no-audio
```

With `--automation-play`, the exit code tells the result of the last replay
(with a window, when you close it):

| Exit code | Meaning |
|-----------|---------|
| 0 | all the checks passed |
| 1 | a check failed, or the replay was interrupted (window closed before the end, <kbd>Ctrl</kbd>+<kbd>c</kbd>, `--time-limit` reached) or another error occurred |
| 2 | the device disconnected |


### Screenshot verification

A check passes as soon as a video frame matches the screenshot. Each new frame
is compared until one matches or the **verify timeout** expires (5 seconds by
default), so a slow device has time to catch up:

```bash
scrcpy --automation-play=my_scenario/ --automation-verify-timeout=10000  # 10 seconds
```

The expected result is not checked immediately after the gesture. Doing so
could match the screen _before_ the action took effect, for example when the
action has no immediate visual feedback. scrcpy first waits the settle delay
used during recording (`settle_delay_ms`). That is when the expected result
was captured. If the next action was started sooner during recording, it waits
only that time instead, so the replay is never slower than the recording.

Images are compared by blocks of 16×16 pixels: a block matches if, for each
color channel, its average differs by at most 24 (out of 255). This absorbs
video compression artifacts and small rendering differences, but catches
layout and content changes. The similarity is the percentage of matching
blocks. A check passes if it is at least the **match threshold**, 99.5% by
default:

```bash
scrcpy --automation-play=my_scenario/ --automation-match-threshold=98
```

Lower it if parts of the screen change between runs, such as the status bar
clock, notifications or blinking cursors. On a typical phone screen, the
status bar is a few percent of the blocks.

The device screen does not need to have the same resolution as during
recording: positions are scaled to the current video size, and screenshots are
compared after scaling, as long as the aspect ratio is the same (within 2%).
For example, a scenario recorded with `--max-size=1024` can be replayed
without it. If the aspect ratio differs (another device model, or another
orientation), the check fails.


### Position jitter

By default, the gestures are replayed at exactly the recorded positions. To
vary them between runs, offset each gesture by a random amount of at most a
few pixels on each axis:

```bash
scrcpy --automation-play=my_scenario/ --automation-jitter=5
```

The offset is in pixels of the video frame (with `--max-size`, a frame pixel
can be larger than a device pixel). A tap or a long press is moved as a whole
(press and release at the same offset), so it stays a tap; the start and the
end of a swipe are moved independently. Positions are kept inside the screen.

This also checks that a scenario does not depend on hitting an exact pixel.
Keep the jitter well below the size of the targets (buttons, list items),
otherwise a tap may miss its target and the replay fail. The value is limited
to 100 pixels.

Note that this only varies the positions: the replayed gestures are still
injected by scrcpy, with the recorded timing and straight-line swipes.


### Report

To save a report, give a directory (created if needed):

```bash
scrcpy --automation-play=my_scenario/ --automation-report=my_report/
```

```
my_report/
├── report.json
├── 002_swipe_actual.png  # the screen at the end of a failed check
└── 002_swipe_diff.png    # mismatched blocks in red
```

`report.json` lists the checks that were run:

```json
{
  "version": 1,
  "result": "failed",
  "match_threshold": 99.50,
  "actions_total": 3,
  "actions_played": 2,
  "checks": [
    {
      "action": 1,
      "type": "tap",
      "kind": "precondition",
      "status": "passed",
      "screenshot": "001_before.png",
      "similarity": 100.00,
      "elapsed_ms": 11
    },
    {
      "action": 1,
      "type": "tap",
      "kind": "expected",
      "status": "passed",
      "screenshot": "001_tap.png",
      "similarity": 99.87,
      "elapsed_ms": 1012
    },
    {
      "action": 2,
      "type": "swipe",
      "kind": "expected",
      "status": "failed",
      "screenshot": "002_swipe.png",
      "similarity": 81.63,
      "elapsed_ms": 5000,
      "actual_screenshot": "002_swipe_actual.png",
      "diff_screenshot": "002_swipe_diff.png"
    }
  ]
}
```

| Field | Meaning |
|-------|---------|
| `result` | `passed`, `failed` or `interrupted` |
| `actions_played` | number of gestures injected |
| `kind` | `precondition` (before the action) or `expected` (after the action) |
| `status` | `passed`, `failed` (no frame matched before the timeout), `error` (the screenshot could not be read, or no frame was received) or `interrupted` |
| `similarity` | percentage of matching blocks for the last frame compared (absent if none) |
| `elapsed_ms` | time from the start of the check until a frame matched (or the timeout) |
| `actual_screenshot`, `diff_screenshot` | _(failed checks only)_ files in the report directory |

The diff image is the actual screen, grayed, with the mismatched blocks in
red.


### Editing a recording

`script.json` can be edited by hand, for example to remove an action (and its
screenshots), or to replace an `expected_screenshot` with `null` to skip a
check whose screen is not deterministic. Screenshots can be replaced with
other images as long as they have the same aspect ratio as the device screen
(PNG in 8-bit RGB, RGBA or grayscale, or BMP). Screenshot names are file
names (no `/`), relative to the recording directory.


## Requirements and limitations

### Panel and recording

 - Control and video playback must be enabled: `--automation` and
   `--automation-record` are incompatible with `--no-control`, `--no-video`,
   `--no-playback`, `--no-window`, `--video-source=camera` and OTG mode.
 - The mouse must be in SDK mode (`--mouse=sdk`, the default). UHID and AOA
   mice work with relative motion, which has no absolute positions to record
   (and the mouse would be captured, so the panel could not be clicked).
 - Hardware decoding is disabled (screenshots are converted from
   software-decoded frames). `--hwdec=vaapi` (or another explicit hardware
   decoder) is rejected.
 - The window keeps the panel on the right: its aspect ratio is not locked to
   the device screen (`--window-aspect-ratio-lock` has no effect), and
   `--window-width` sets the width of the device screen area.

### Replay

 - Control and video must be enabled: `--automation-play` is incompatible with
   `--no-control`, `--no-video`, `--video-source=camera` and OTG mode. With
   `--no-window`, the replay runs without the panel (and any mouse mode is
   accepted).
 - `--automation-play` and `--automation-record` cannot be used together (but
   both recording and replay are available from the panel).
 - Hardware decoding is disabled, as for recording.
 - The gestures are replayed as recorded, so the device must start from the
   same state. Record a precondition (the first action always has one) to
   detect a wrong starting point early.
 - Swipes are replayed in a straight line at constant speed (intermediate
   positions are not recorded). Flings that depend on the release velocity may
   scroll a different distance than during recording.
 - The screenshots compare the whole screen. Dynamic content (clock,
   animations, video, ads) may require a lower threshold or `null`
   expectations.
