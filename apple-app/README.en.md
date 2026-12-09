# AgenticOS Apple App prototype

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

The macOS and iPadOS apps share a boot menu, environment manager and ARM64 Linux userspace compatibility layer. Both launch the `agenticos-desktop` ELF executable from the distribution. On macOS the installer verifies and unpacks the APK. On iPadOS the build extracts a payload from signed APKs, and the app checks the SHA-256 hashes of the payload and ELF when installing an environment.

## Features

- Choose **Install AgenticOS ARM64** to create independently bootable environments. Each has its own `linux-root`, AgenticFS volume and conversation history under `AgenticOS/Environments/<UUID>` in Application Support. **Power → Shut down now** ends the Linux session and returns to the environment menu. Deleting an environment requires confirmation.
- Unicorn executes guest CPU instructions. The project supplies the ELF loader, Linux system call adapters, isolated paths, and `fbdev` and `evdev` devices. On macOS, AppKit displays the framebuffer and forwards keyboard and mouse input. On iPadOS, the app embeds Python and Unicorn’s TCI interpreter. The graphics worker ABI sends desktop composition, the conversation ribbon and triangle scenes to Metal. The compatibility layer and Metal share pixel memory. Metal presents each `fbdev` update and UIKit forwards touch input. [Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [Embedding Python on iOS](https://docs.python.org/3.14/using/ios.html)
- Tests cover desktop windows, the conversation ribbon, console input and data volumes. Linux enumerates the wired `eth0` interface through rtnetlink and sysfs. Apple’s network stack handles IPv4 and IPv6 TCP and UDP sockets and supplies DNS and available routing information. iPadOS manages the underlying Wi-Fi or wired connection.
- The desktop microphone and the toolbar’s **Voice conversation** action use the device microphone. On iPadOS 26 and macOS 26 or later, the first use downloads speech resources for the selected language. Recognition then works offline. **Read reply aloud** uses system audio output. General Linux audio devices, service management, subprocesses and the full `agenticos --linux-desktop` service are still under development.
- Under **Model settings → Local AI**, download a GGUF model that fits the device’s memory. The app checks its size and SHA-256 hash and runs it with bundled llama.cpp, using the GPU on Metal-capable devices. Environments on one device share model weights and keep separate conversation histories.
- Model settings support OpenAI-compatible `/v1/responses` endpoints. Use HTTPS for remote services. A local model server on the Mac can use `http://127.0.0.1`. API keys are kept in process memory for the current session.
- Models can call `linux_uname`. The Swift runtime loads the installed static ARM64 ELF, implements the A64 instructions and Linux ABI calls it needs (`uname`, `write` and `exit`), and returns the output to the model. [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux system call conventions](https://man7.org/linux/man-pages/man2/syscall.2.html)

## Build and run on macOS

Prepare Xcode, Zig, the ARM64 release APKs and their public signing key. On the first build, Xcode fetches the pinned llama.cpp XCFramework and verifies its hash. If desktop assets are missing after checkout, run `scripts/prepare-source-assets.sh` followed by `cargo run --locked --release --bin image-build -- --resources` from the repository root. Then run the commands below from `apple-app/`.

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

The preparation script uses the OTA ARM64 release directory identified by `VERSION` and the key at `build/host/installer/trust/package.rsa.pub`. Override the repository and trust locations with `AGENTICOS_ARM64_REPOSITORY` and `AGENTICOS_APK_TRUST`. The script prepares Unicorn and builds `apk-tools` with Meson, Ninja, OpenSSL and zstd. The app uses `/usr/bin/python3` to load its bundled userspace runtime. If Zig is installed in a custom location, set `AGENTICOS_ZIG` in Xcode.

After installing an environment, select **Start** in the list. Press `F9` on the Linux desktop to open the AgenticOS console. Minimum deployment targets are iPadOS 17 and macOS 14.

## Run on a physical iPad

From `apple-app/`, run `sh Scripts/prepare-ipad-userland.sh` to prepare the pinned embedded Python runtime, the AArch64-only Unicorn interpreter and the verified ARM64 Linux payload. Register the iPad and enable Developer Mode. Replace DEVICE_ID and TEAM_ID below with the device and developer team identifiers.

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

You can also select the iPad in Xcode and press **Run** to install and open the app. Install an ARM64 environment and start it. The desktop opens full screen. Pinch inward with five fingers to reveal the toolbar, then tap **Full screen** to hide it again. If iPadOS intercepts the gesture, turn off four- and five-finger app switching in **Settings → Multitasking & Gestures**. The iPadOS multitasking settings control the app’s window size. [iPad gesture settings](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

Once a local model finishes downloading, the current desktop conversation can use it. To switch, select another installed model in **Model settings** or save a Responses API configuration. Install models from the app toolbar. The distribution’s Alpine installer depends on APK and OpenRC, so the Apple app handles model downloads and inference.

On first use, allow microphone access and wait for speech resources to download. The transcript appears as you speak. After you start speaking, three seconds of silence ends the recording. Tap the microphone again to finish sooner. **Voice conversation** sends the transcript to the selected model. The full-screen conversation shows your question, then displays and reads the reply aloud. Dictation in a desktop text field inserts editable text. [Apple on-device speech resources](https://developer.apple.com/documentation/speech/assetinventory)

**Console** sends Linux `F9`. **Keyboard** lets you type into the desktop using the iPad keyboard. The Xcode device test `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop` writes `/ipad-resume.txt`, shuts down from the guest’s power menu, checks that the OS menu reappears, then reopens the app and reads the file back.

## Display and performance diagnostics

At desktop startup, macOS and iPadOS convert the available display area to physical pixels. Those dimensions determine the framebuffer size and pointer or touch coordinates. ARM64 and x64 PCs use the display mode reported by the Linux framebuffer. All three paths share logical desktop scaling to keep controls usable. Resizing the app window scales the current image. Linux picks up the new framebuffer mode at the next launch.

The iPad app passes the screen refresh rate reported by `CADisplayLink` to `fbdev`. For releases that schedule the conversation ribbon at a fixed 30 Hz, the compatibility layer matches the ELF and its scheduling instructions before timing the next frame to the screen. If the pixel writer also matches, the Apple CPU writes the ribbon pixels directly. Both optimizations ship in the signed app and preserve the installed Linux ELF.

The iPad Metal and PC Vulkan renderers sample the bright ribbon lines in panel pixels. Subpixel blending smooths diagonals and curves. When the Linux mask buffer has enough capacity, the Apple CPU rebuilds the mask and preserves window occlusion. `native_orb_mask` records rebuild time. The `ribbon_frames` field of `ipad_native_orb_blit` counts pixel-rendered frames.

On full desktop redraws, the Apple CPU fills ribbon mask rows after checking the release instructions and memory bounds. `native_bulk_memory operation=glow_fill` reports calls and bytes. Set `TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1` to disable this optimization and compare frame pacing at the same resolution and animation duration.

After matching the release’s `memcpy` and `memset` instruction sequences, the Apple CPU performs bulk operations within verified memory ranges and permissions. In `desktop.log`, `native_bulk_memory` reports calls and bytes. Input wakes the desktop within its Linux wait deadline. Once Metal finishes reading the latest frame buffer, the compatibility layer updates it in place and copies only changed 512-byte blocks. While the GPU is reading it, the layer uses a free buffer, and `ipad_frame_transfer` reports actual bytes copied alongside the full-frame baseline.

After Linux finishes clipping and updating antialiasing data, the Apple CPU fills rectangle rows in batches if the release instructions and memory ranges match. `native_bulk_memory operation=rectangle_fill` reports the area processed. Rerun the drag test with `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` to disable this path.

The Apple CPU handles single-pixel and four-quadrant antialiasing blends and status-bar fills after instruction matching. Linux handles clipping, layer sampling and edge index allocation. `native_bulk_memory` counts `coverage_pixel`, `coverage_quadrants` and `status_fill` operations. Set `TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1` to disable all three for a drag test comparison.

Glyph drawing preserves Linux clipping and channel order. After instruction and memory checks, NEON blends eight pixels at a time. Rows that need samples from an underlying layer use the desktop’s own sampling path. Rerun the drag test with `TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1` to compare. In `desktop.log`, `operation=glyph_row` reports rows processed and bytes covered.

The Apple CPU can clear allocated antialiasing edge data in batches after checking memory permissions and bounds. Look for `operation=edge_clear` in `desktop.log` and use `TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1` to compare against interpreted execution.

When the instructions and memory layout match and no external layers are active, the Apple CPU can detect changed areas of the desktop. Linux manages frame memory when dimensions, format or layers change. `native_damage` records comparisons and elapsed time. `testDesktopWindowDragging` drags a window on the device and captures the result. Use `TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1` to select interpreted execution. Drag intervals include Linux redraw, change detection and touch processing. Compare `present_ms` with `ipad_drawable_presented` to distinguish processing time from actual presentation. Set `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10` to drag the window back and forth ten times in one device test.

`testConversationFramePacing` opens conversation mode and captures the ribbon. After shutdown, the environment’s `desktop.log` contains actual presentation timestamps under `ipad_drawable_presented` and Metal composition statistics. Set `TEST_RUNNER_AGENTICOS_PACING_SECONDS=65` for a 65-second sample or `TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1` for a software composition baseline. The Linux worker retains the diagnostic label `renderer=vulkan`. Identify the active backend by the `Apple Metal` device name and `ipad_metal_composition`.

The iPad’s 64-bit TCI interpreter passes arguments to native helpers in consecutive registers and preserves register values needed after a call. The interpreter groups consecutive constant loads with the helper call or memory store that follows them. Linux system calls read the call number and six arguments in one batch. Graphics callbacks also reuse their own register buffers. To run the regression test on macOS, use Python with the Unicorn bindings and point `LIBUNICORN_PATH` at the macOS ARM64 TCI library built from the same sources. The test checks SIMD table lookups, subtraction callbacks, results across scheduling slices, and the resume address after a memory fault. [Native helper call test](Scripts/tci-call-smoke.py)

## Linux graphics APIs on Metal

The ARM64 glibc guest loads Mesa Venus through the Linux Vulkan loader. The app decodes Venus commands in process and submits them to Metal through MoltenVK. EGL provides offscreen pbuffers, and Mesa Zink translates desktop OpenGL to Vulkan. Host-visible buffers use shared memory. The built-in desktop compositor retains its own Metal pipeline.

The preparation scripts require CMake, Ninja, Zig, `pkg-config`, and Python 3 with `venv`. For an existing build, run `sh Scripts/prepare-mesa-metal.sh macosx` or `sh Scripts/prepare-mesa-metal.sh iphoneos` from `apple-app`. Each Linux environment installs the verified libraries on first use.

Build `Guest/mesa-smoke.c` with an ARM64 Linux glibc toolchain and EGL, GL and Vulkan development packages, linking `-lEGL -lGL -lvulkan`. On Mac run `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke`. On iPad copy the ELF to `tmp/agenticos-mesa-smoke.elf` in the app container and run `testDesktopWindowDragging` with `TEST_RUNNER_AGENTICOS_MESA_SMOKE=1`. Check the device name, GPU readbacks and `mesa_smoke status=0` in `desktop.log`.

Validation covers EGL pbuffers, desktop OpenGL and Vulkan offscreen rendering, and fullscreen Vulkan via `VK_KHR_display` and `VK_KHR_swapchain`. Build [the display smoke test](Guest/vulkan-display-smoke.c) with an ARM64 Linux glibc toolchain and `-lvulkan`. On iPad, FIFO uses the screen refresh period and waits for Metal presentation before releasing each queued frame. Run the test with `--burst` for 120 frames, including identical adjacent frames. Set `AGENTICOS_PROFILE_DESKTOP=1` to record actual `ipad_drawable_presented` timestamps in `desktop.log`. X11, Wayland and musl Mesa presentation remain outside the validated scope. Zink reports missing logic operations, custom border colors and depth clipping control on this backend.

## macOS smoke tests

In an isolated directory, the desktop test verifies and installs two ARM64 AgenticOS APK environments and checks the SHA-256 of the original desktop ELF. It uses AppKit keyboard input and clicks the Linux console’s run button to write different data at the same path in each environment. It closes the app, restarts each environment, checks the saved data and returns to the boot menu. JSON results and screenshots are saved in `.build/native-smoke/`.

```sh
python3 Scripts/native-desktop-smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

The conversation smoke test has the model call a Linux tool, answer using the guest output, then reopens the app and verifies message content, order and IDs.

```sh
python3 Scripts/smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  --base-url http://127.0.0.1:8080/v1 --model qwen3-local
```

Use a service that supports the Responses API and tool calls. If it requires authentication, set `AGENTICOS_SMOKE_KEY` in the environment. Local validation used llama.cpp serving Qwen3 0.6B outside the app. [llama.cpp server documentation](https://github.com/ggml-org/llama.cpp/tree/master/tools/server) · [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF)

## macOS UI test

This test enters model settings in the window, sends a message and checks the tool output and reply after reopening the window. It uses a dedicated bundle identifier and data directory. Run it against a local Responses API service that accepts requests without an API key.

```sh
TEST_RUNNER_AGENTICOS_UI_TEST_BASE_URL=http://127.0.0.1:8080/v1 \
TEST_RUNNER_AGENTICOS_UI_TEST_MODEL=qwen3-local \
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-ui \
  -parallel-testing-enabled NO ARCHS=arm64 CODE_SIGN_IDENTITY=- \
  AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.uitesthost test
```
