# Server (`server/`)

Package root: `server/src/main/java/com/genymobile/scrcpy/`. It is built into a
plain jar/dex (`scrcpy-server`), not an installed APK. It runs through
`app_process` as the `shell` user. minSdk is 21; some features need a higher
version (camera ≥ 31, new display ≥ 29).

## Startup

`Server.main(args)` → `internalMain` → `Options.parse(args)`. The arguments are
`<client version>` followed by `key=value` pairs. The version must match the
client exactly. Then `scrcpy(options)`:

1. Feature/version checks, `CleanUp.start()` (a separate process that restores
   settings such as show_touches, stay_awake and display power when the server
   dies), `Workarounds.apply()` (fakes an app context for hidden APIs).
2. `DesktopConnection.open()` connects (or accepts, in forward mode) the video,
   audio and control sockets on the local abstract socket
   `scrcpy_<scid>`, and optionally sends the device name.
3. Builds the `AsyncProcessor`s:
   - `Controller` (if control): reads `ControlMessage`s and injects them.
   - Audio: an `AudioCapture` (`AudioDirectCapture` for mic and other sources,
     `AudioPlaybackCapture` for output) plus `AudioEncoder` (MediaCodec) or
     `AudioRawRecorder`, writing through a `Streamer`.
   - Video: a `SurfaceCapture` (`ScreenCapture`, `NewDisplayCapture` or
     `CameraCapture`) feeding `SurfaceEncoder` (MediaCodec with an input
     surface), writing through a `Streamer`.
4. Starts them all and runs `Looper.loop()` until a `Completion` reports that
   every processor finished (or one failed fatally). Then everything is
   stopped, joined and closed.

## Packages

| Package | Contents |
|---------|----------|
| (root) | `Server`, `Options` (argument parsing), `CleanUp`, `Workarounds`, `FakeContext`, `AndroidVersions`, `AsyncProcessor` |
| `device/` | `DesktopConnection` (sockets), `Streamer` (12-byte headers + packets), `Device` (key injection helpers, power, rotation, clipboard, app start) |
| `video/` | `SurfaceCapture` (abstract: `init`, `prepare`, `start(Surface)`, `getSize`, `applyNewVideoConstraints`), `ScreenCapture` (mirror an existing display), `NewDisplayCapture` (create a virtual display), `CameraCapture`, `SurfaceEncoder` (encode loop, auto-downsize on error, reset/session packets), `VideoConstraints`, `CaptureControl` |
| `audio/` | capture implementations, `AudioEncoder`, `AudioRawRecorder`, `AudioCodec`/`AudioSource` enums |
| `control/` | `ControlChannel`, `ControlMessageReader` (deserializes client messages), `Controller` (dispatches messages, injects input via `InputManager`), `PointersState` (multi-touch state), `PositionMapper` (client frame coordinates → device display coordinates), `UhidManager`, `DeviceMessageSender`/`Writer` (clipboard, acks, uhid output), `KeyComposition` (text → key events) |
| `display/` | `DisplayInfo`, `DisplayMonitor`/`DisplayPropertiesTracker` (react to rotation and size changes → restart capture), `DisplayResizeDebouncer` |
| `opengl/` | `OpenGLRunner`, `AffineOpenGLFilter`: GPU transform for crop, orientation, angle and filtering on the capture path |
| `model/` | `Size`, `Point`, `Position`, `Orientation`, `Codec`, `NewDisplay`, `DeviceApp`, ... |
| `wrappers/` | reflection wrappers around hidden system services: `ServiceManager`, `InputManager`, `DisplayManager`, `WindowManager`, `SurfaceControl`, `DisplayControl`, `ClipboardManager`, `ActivityManager`, `PowerManager`, `StatusBarManager`, `ContentProvider` |
| `util/` | logging (`Ln`), `Settings`, `IO`, `Binary`, `CodecUtils`, `Command`, `Threads`, ... |

## Input injection

`Controller.handleEvent()` switches on `ControlMessage.TYPE_*`. A touch event
(`injectTouch`) works like this:

1. `PositionMapper.map(position)` converts the client's frame coordinates and
   frame size into display coordinates. The event is dropped if the frame size
   no longer matches (for example after a rotation).
2. `PointersState` tracks the active pointers. A `MotionEvent` is built with
   `ACTION_DOWN`, `ACTION_POINTER_DOWN`, `ACTION_MOVE` and so on.
3. The event is injected through `InputManager.injectInputEvent` with a
   display id.

Keycodes use `KeyEvent`. Text is turned into key events with `KeyComposition` /
`KeyCharacterMap`. UHID messages create and drive `/dev/uhid` virtual devices.

## Tests

The unit tests are in `server/src/test/java`: control message reader, device
message writer, binary helpers, codec options, string utils, and the command
parser. Run them with `./gradlew test` (this needs the Android SDK).
