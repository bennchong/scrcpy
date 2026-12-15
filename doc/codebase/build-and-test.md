# Building and testing

User-facing instructions: [`doc/build.md`](../build.md). This page is a quick
reference for development.

## Client (meson + ninja)

Dependencies: FFmpeg (libavformat, libavcodec, libavutil, libswresample),
SDL3 ≥ 3.2, and optionally libusb-1.0 (`-Dusb`), libavdevice (`-Dv4l2`),
libva/libdrm (`-Dvaapi`).

```bash
# debug build of the client only, using a prebuilt server
meson setup x --buildtype=debug -Dcompile_server=false \
      -Dprebuilt_server=/path/to/scrcpy-server
ninja -C x
./run x                # runs the dev build (sets SCRCPY_SERVER_PATH / icon dir)
meson test -C x        # unit tests (only built when buildtype=debug)
```

### Headless container (no distro SDL3)

Ubuntu 24.04 ships FFmpeg 6.1 but not SDL3. To compile-check the client:

```bash
apt-get install -y libavcodec-dev libavformat-dev libavutil-dev \
    libswresample-dev libavdevice-dev libusb-1.0-0-dev cmake meson
git clone --depth 1 --branch release-3.2.24 https://github.com/libsdl-org/SDL.git
cmake -S SDL -B SDL/build -DCMAKE_BUILD_TYPE=Release -DSDL_TESTS=OFF
cmake --build SDL/build -j"$(nproc)" && cmake --install SDL/build
meson setup x --buildtype=debug -Dcompile_server=false -Dv4l2=false -Dvaapi=false
ninja -C x && meson test -C x
```

You can't run the app end to end without a device (adb) and a display, but the
unit tests run headless.

## Server (Gradle)

```bash
export ANDROID_SDK_ROOT=~/Android/Sdk
./gradlew assembleRelease   # or: server/build_without_gradle.sh
./gradlew test              # server unit tests
```

## Unit tests (client)

They live in `app/tests/test_*.c` and are registered in the `tests` list at the
bottom of `app/meson.build`, each with its own source list. Every test is a
small `main()` that calls `assert()`-based test functions, compiled with
`-DSC_TEST`. Existing suites: adb parser, audiobuf, binary, cli, control msg
serialization, device msg deserialization, orientation, str, strbuf, timeout,
vecdeque, vector, and **automation** (gesture classification and JSON script
serialization for the action recorder).

## Releases

`release/` holds the per-platform build scripts. `app/deps/*.sh` build static
FFmpeg and SDL. Note that the release FFmpeg is configured with
`--disable-everything` and `--disable-swscale`. This is why the automation
recorder converts YUV→RGB with SDL (`SDL_ConvertPixelsAndColorspace`) rather
than swscale. It encodes PNG with the FFmpeg PNG encoder when one is available
(`--enable-encoder=png` was added to `app/deps/ffmpeg.sh`), and otherwise
falls back to BMP (`SDL_SaveBMP`). The automation player loads the
screenshots with the FFmpeg PNG decoder (`--enable-decoder=png`, already
enabled for the window icon), or with `SDL_LoadBMP` for `.bmp` files.
