# Steam Remote Play PS4

An experimental, unofficial Steam Remote Play client for PlayStation 4 running GoldHEN. Your PC runs the game and streams it over your local network. The PS4 plays the video and stereo Opus audio and sends input from one DualShock 4.

[Setup and troubleshooting](docs/usage.md) | [Architecture and release workflow](docs/architecture.md)

## Compatibility

An earlier build was tested by a user on a physical PS4 running system software **13.02** with GoldHEN. Check the release notes for the verification status of each new build.

## 0.2.15 test interface

Move left/right to select a discovered PC. Cross connects, Square pairs again. The plus tile pairs the last selected host. Press Down then Cross to open Settings. Use left/right on Stream quality to cycle the video modes. Diagnostics always start off. Open the two-finger menu and choose Stream settings > Performance overlay to toggle the FPS counters and graph for this app run. RX, DEC and OUT indicate received, decoded and submitted frames per second. FLIP counts video flips observed via VideoOut, excluding UI redraws. The graph shows 100 recent observed frame intervals, capped at 48 ms. Peak timing values in the log are microseconds. Logging is asynchronous and bounded.

During video playback rest two fingers on the touchpad for 650 ms without clicking. Navigate with Up/Down, confirm with Cross and return with Circle. Triangle switches between Big Picture and Desktop by reconnecting. If buttons stop working after a game ends, Steam has left you on the Windows desktop: choose Steam button (or hold L1 + R1 + OPTIONS) or Reopen Big Picture. Since 0.2.15 the app also presses the Steam button once by itself 1.5 seconds after Steam leaves Big Picture (not yet verified on a console). Stream settings changes the profile for the next connection. Screen size opens live calibration. Disconnect ends the session.

### Hardware decoding

All HW profiles now use pipeline depth 1, so a frame is not held until the next one arrives. Depth 2 is tried if depth 1 cannot start, then software. Decoded surfaces are in CPU-cached Onion memory instead of Garlic. Steam lowers its target frame rate when the reported decode time is high, so both affect FPS as well as latency. If decoding plus copying still takes longer than one frame interval for two seconds in a row, the app switches to FFmpeg for that session and the overlay shows SW fallback. A 0.2.13 console log showed about 10 ms of decoding and 1.2 ms of copying per 1080p frame. Since 0.2.14 Videodec2 is reset and continues when Steam changes resolution, which a console log confirmed.

The mint line in the optional performance overlay reports the active depth. API is average time inside the decoder call, COPY is average NV12 transfer time and AGE is average input-to-output time, in microseconds. Q is peak pending count, LAG is the largest number of frames held back and FIFO counts frames matched without a picture tag. Per-second samples including maxima are in the log.

## Quick start

1. On your PC, enable **Steam > Settings > Remote Play** and leave Steam running. Connect the PC and PS4 to the same local network.
2. Download the PKG from [GitHub Releases](https://github.com/ivanopolo30-dot/steam-remote-play-ps4/releases), install it using Package Installer, and open **Steam Remote Play PS4**.
3. Select your PC with the D-pad and press **Cross**. If the PS4 displays a PIN, enter it in **Steam > Settings > Remote Play > Pair Steam Link**. The client saves the pairing and starts Steam Big Picture. Press **Square** in the host list to pair again.
4. Launch a controller-compatible game in Big Picture. Press **OPTIONS + touchpad click** to end the stream. During gameplay, a touchpad click sends Back.

## Video profiles

Press **R1** in the host list to change the mode. Your selection is saved and applied on the next connection. A fresh installation defaults to **1080p**. Every mode requests 60 FPS.

| Mode | Consoles | Requested bitrate limit |
| --- | --- | ---: |
| 4K / 60 FPS | PS4 Pro | 60 Mbps |
| 2K / 60 FPS | PS4 Pro | 35 Mbps |
| 1080p / 60 FPS | all | 20 Mbps |
| 720p / 60 FPS | all | 11 Mbps |

All modes decode H.264 with the PS4 system module `libSceVideodec2`. 1080p and 720p fall back to FFmpeg if it fails. If a Pro cannot decode or draw 4K or 2K within a 60 FPS frame for two seconds, the app reconnects one mode lower. Steam never sends more than the PC renders: 4K needs a 4K desktop or game. 4K and 2K are not yet verified on a console. Actual resolution and frame rate depend on Steam, the network, and the PS4.

## Screen fit

Open display calibration with **OPTIONS** in the host list or **L3 + R3** during a stream. Use **L1** to select the top-left corner, **R1** to select the bottom-right corner, and the D-pad to move the selected corner. Press **Triangle** to switch between **Fill**, which crops to fill the area while preserving aspect ratio, and **Fit**, which shows the entire frame and may leave black bars.

Version 0.2.4 defaults to **Fit** and applies it automatically as the incoming frame changes aspect ratio. Upgrades switch older configurations to Fit while retaining calibration within the display bounds. A 16:9 stream fills a 16:9 screen, while ultrawide frames may have black bars above and below. Press **Square** to restore full-screen defaults, **Cross** to save, or **Circle** to exit without saving.

## Diagnostics

The in-stream overlay shows the current decoder (**HW**, **SW**, or **SW fallback**) and the rates for frames received (**RX**), decoded (**DEC**), and submitted to VideoOut (**OUT**). It also shows average video packet processing and frame preparation times in microseconds. Frame preparation includes conversion directly into the display buffer.

Each launch writes its own log to `/data/steam-remote-ps4-logs/`, which can be opened over FTP. The newest 30 are kept. They record connection stages, decoder fallback errors, and periodic frame rates. If RX drops, compare that interval with `logs/streaming_log.txt` in the Steam installation on your PC. If RX and DEC stay steady while OUT drops, investigate the PS4 display path. Share relevant log excerpts without pairing files.

- `Pairing (7)` means Steam rejected the pairing request.
- `Stream (7)` means Steam reported missing drivers on the PC.
- If the PS4 cannot open the audio output, video continues and the audio error is logged.

## Build on Linux x86-64

Install Clang/LLD, NASM, CMake, GNU Make, Git, curl, tar, and [OpenOrbis 0.5.4](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/tag/v0.5.4). The SDK's `PkgTool.Core` may require OpenSSL 1.1. If needed, point `LD_LIBRARY_PATH` to a local directory containing `libcrypto.so.1.1` and `libssl.so.1.1`.

```bash
export OO_PS4_TOOLCHAIN=/absolute/path/to/OpenOrbis/PS4Toolchain
export PS4_DEPS="$PWD/deps"
bash scripts/dependencies.sh
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$PWD/scripts/orbis.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
bash scripts/package.sh
```

The dependency script fetches pinned sources and builds FFmpeg. The package script writes and validates the PKG in `dist/`. GitHub Actions can also build and validate the package. Performance, firmware compatibility, and input latency require testing on a physical PS4.

## Source and licenses

- The application is licensed under GPL-3.0-only. See [LICENSE](LICENSE).
- The Steam Remote Play protocol implementation uses [IHSlib](https://github.com/kxn/ihslib/tree/04688d19951c68bedc4370234cc1752043632cb3) from the [IHSplay](https://github.com/mariotaku/ihsplay) project, under LGPL-3.0-or-later.
- The package uses [FFmpeg](https://ffmpeg.org/) 6.1.4 for H.264 decoding (LGPL), [Opus](https://github.com/xiph/opus) 1.5.2 (BSD-3-Clause), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 2.28.10 (Apache-2.0 or GPL-2.0-or-later), and [protobuf-c](https://github.com/protobuf-c/protobuf-c) 1.5.2 (BSD-2-Clause). See the upstream sources for license terms.
- The package includes helper modules from [OpenOrbis 0.5.4](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/tree/v0.5.4).
- References for the PS4 hardware decoder ABI include [Moonlight DX PS4](https://git.fourletterworkshop.com/moonlight-dx-ps4/blob/main/src/moonlight/VideoDecoder.cpp) and [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/videodec/videodec2.h).
- The UI uses [Atkinson Hyperlegible](https://github.com/google/fonts/tree/main/ofl/atkinsonhyperlegible) (OFL) drawn with the public domain [stb_truetype](https://github.com/nothings/stb). This project is unaffiliated with Valve or Sony.
