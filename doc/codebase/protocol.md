# Client ↔ server protocol

Also see [`doc/develop.md`](../develop.md).

## Connection

- The client generates a random 31-bit `scid`. The socket name is
  `scrcpy_<scid as %08x>`, so several scrcpy instances can run against one
  device.
- **Reverse tunnel (default):** the client listens on a local port
  (`--port`, default 27183–27199) and runs `adb reverse
  localabstract:scrcpy_xxx tcp:PORT`. The server then *connects* to the client,
  once per enabled socket.
- **Forward tunnel** (fallback, or `--force-adb-forward`): the server listens,
  and the client connects and retries until it succeeds. In this mode the
  server sends a dummy byte on the first socket so the client can detect that
  the connection is established.
- Socket order: video, audio, control. Any of them may be disabled. The first
  socket carries the 64-byte device name (`send_device_meta`).

## Media streams (video and audio sockets)

1. **Codec meta** (`send_codec_meta`): a 4-byte codec id (ASCII, for example
   `h264`, `h265`, `av1 `, `opus`, `aac `, `flac`, `raw `). A codec id of 0
   means the stream is disabled, and 1 means an error. For video, the initial
   size follows.
2. Then a sequence of 12-byte headers (see `demuxer.c:sc_demuxer_recv_header`):
   - **Session packet** (MSB = 1, video only): new video width and height,
     and a "client resized" flag. Sent when the capture restarts with a new
     size (rotation, resize, reset).
   - **Media packet**: an 8-byte PTS with flags (bit 62 = config packet,
     bit 61 = key frame), a 4-byte size, then the raw `MediaCodec` output.

## Control socket: client → server

Serialized by `app/src/control_msg.c` (`sc_control_msg_serialize`) and parsed
by `server/.../control/ControlMessageReader.java`. The first byte is the type:

| # | Type | Payload (big-endian) |
|---|------|----------------------|
| 0 | INJECT_KEYCODE | action u8, keycode u32, repeat u32, metastate u32 |
| 1 | INJECT_TEXT | len u32 + UTF-8 (≤ 300 bytes) |
| 2 | INJECT_TOUCH_EVENT | action u8, pointer id u64, position (x i32, y i32, w u16, h u16), pressure u16 (fixed point), action button u32, buttons u32 |
| 3 | INJECT_SCROLL_EVENT | position, hscroll i16, vscroll i16 (fixed point), buttons u32 |
| 4 | BACK_OR_SCREEN_ON | action u8 |
| 5–7 | EXPAND_NOTIFICATION_PANEL / EXPAND_SETTINGS_PANEL / COLLAPSE_PANELS | – |
| 8 | GET_CLIPBOARD | copy key u8 |
| 9 | SET_CLIPBOARD | sequence u64, paste u8, len u32 + text |
| 10 | SET_DISPLAY_POWER | on u8 |
| 11 | ROTATE_DEVICE | – |
| 12–14 | UHID_CREATE / UHID_INPUT / UHID_DESTROY | id, vendor/product, name, report descriptor / data |
| 15 | OPEN_HARD_KEYBOARD_SETTINGS | – |
| 16 | START_APP | len u8 + name |
| 17 | RESET_VIDEO | – |
| 18–20 | CAMERA_SET_TORCH / ZOOM_IN / ZOOM_OUT | on u8 / – |
| 21 | RESIZE_DISPLAY | width u16, height u16 |
| 22 | SCAN_FILE | len + path |

The two sides must stay in sync. Tests: `app/tests/test_control_msg_serialize.c`
and `server/src/test/.../ControlMessageReaderTest.java`.

## Control socket: server → client (device messages)

Written by `DeviceMessageWriter.java` and read by `app/src/device_msg.c`:
`CLIPBOARD` (text), `ACK_CLIPBOARD` (sequence), `UHID_OUTPUT` (id + data).

## Coordinates

All positions sent by the client are in **video frame coordinates** together
with the frame size the client saw. The server's `PositionMapper` maps them to
the display (handling crop, orientation and scaling) and ignores events whose
frame size is stale. The automation recorder stores clicks in these same frame
coordinates, which makes the recordings independent of the window size.
