# Automation

scrcpy can record what you do in its window so that the scenario can be
automated later. Each recorded action comes with a screenshot of the
**expected result page**: what the device screen looked like once the action
had taken effect.

_This is the first automation feature: recording clicks. Replaying a recording
and checking the result screenshots are not implemented yet. The recording
format is designed for that next step._


## Record clicks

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

When you close scrcpy, the recording is complete. If the last action was less
than a settle delay ago, scrcpy first waits for its expected result to be
captured.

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

Press <kbd>MOD</kbd>+<kbd>a</kbd> to pause recording. For example, you can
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


## Requirements and limitations

 - Control and video playback must be enabled: `--automation-record` is
   incompatible with `--no-control`, `--no-video`, `--no-playback`,
   `--no-window`, `--video-source=camera` and OTG mode.
 - The mouse must be in SDK mode (`--mouse=sdk`, the default). UHID and AOA
   mice work with relative motion, which has no absolute positions to record.
 - Hardware decoding is disabled while recording (screenshots are converted
   from software-decoded frames). `--hwdec=vaapi` (or another explicit hardware
   decoder) is rejected.
