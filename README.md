# PSXAVEnc HD for Android

[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL%202.0%2B-blue.svg)](LICENSE)

An open-source Android port and modern Jetpack Compose application for **psxavenc-hd** (enhanced fork of `psxavenc-0.2.1` by [ggieggie](https://github.com/ggieggie/psxavenc-hd)). This app packages the complete native C encoding engine into `libpsxavenc.so` paired with FFmpeg libraries (`libavformat`, `libavcodec`, `libavutil`, `libswresample`, `libswscale`) across `arm64-v8a`, `armeabi-v7a`, and `x86_64` architectures.

## Build use

This app was building using **Gemini 4 Hydrogen** from Google AI Studio.

---

## About psxavenc-hd

`psxavenc` is a specialized encoder for audio and video formats used on the original Sony PlayStation (PS1 / PSX) and arcade boards (such as Konami System 573). 

`psxavenc-hd` enhances standard PSX video encoding by removing the traditional per-CD-sector encoding bottleneck and encoding entire video frames at once. While the original PS1 hardware MDEC (Motion Decoder) enforces a strict quantization limit of **65,535 16-bit words per frame** (capping usable resolution to approximately 720×416 SD or ~300,000 pixels), `psxavenc-hd` maximizes visual quality within these architectural bounds.

---

## Features

### 🎬 Video Encoding
- **Whole-Frame MDEC Compression**: Custom DCT, zigzag ordering, quantization (scale 1–63, default 16), and Huffman bitstream generation (BS v2).
- **Resolution Control**: Customizable output width and height with aspect ratio preservation (standard 320×240, 640×480, up to 720×416 / 1280×768 maximum dimensions).
- **Frame Rate Control**: Native 15 fps, 24 fps, or 30 fps playback synchronization.
- **CD-ROM Speed Matching**: Automatic bit budget calculations for 1× (75 sectors/sec) or 2× (150 sectors/sec) CD-ROM playback speeds.

### 🎵 Audio Encoding
- **PlayStation Audio Formats**: Real hardware SPU-ADPCM and CD-XA ADPCM encoders.
- **Flexible Sampling**: 18,900 Hz, 37,800 Hz, 22,050 Hz, 44,100 Hz, and custom frequencies.
- **Bit Depths**: 4-bit (standard PS1 CD-XA) and 8-bit high-fidelity ADPCM.
- **Multi-channel & Interleaving**: Mono, stereo, and multi-channel interleaved chunking with configurable block alignment.
- **Looping Support**: Loop flag injection for seamless audio loops in `.VAG` sound samples.

### 📦 Supported PlayStation Formats

| Format | Output Description | Video | Audio | Sector Size | Typical Use Case |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `str2cd` | PlayStation STR Video (Raw CD Sectors) | BS v2 | None or XA-ADPCM | 2352 bytes | Disc images, full-motion video (FMV) |
| `str2` | PlayStation STR Video (Form 2 Sectors) | BS v2 | None or XA-ADPCM | 2336 bytes | Filesystem FMVs on standard ISOs |
| `sbs2` | Raw BS v2 Frame Stream | BS v2 | None | Variable | Konami System 573 arcade FMVs |
| `xa` | CD-XA Audio (Form 2 Sectors) | None | XA-ADPCM | 2336 bytes | Background music on ISO discs |
| `xacd` | CD-XA Audio (Raw CD Sectors) | None | XA-ADPCM | 2352 bytes | Raw disc audio tracks |
| `spu` | Raw SPU ADPCM | None | SPU-ADPCM (1 ch) | N/A | PS1 Sound RAM (SPU) sound effects |
| `spui` | Interleaved SPU ADPCM | None | SPU-ADPCM (multi-ch) | Custom | Multi-track sound banks |
| `vag` | Standard PS1 VAG Sound Sample | None | SPU-ADPCM (1 ch) | 48-byte header | Game dialogue, sound FX |
| `vagi` | Interleaved VAG Multi-channel Audio | None | SPU-ADPCM (multi-ch) | Padded header | Stereo/surround music tracks |

### 🔄 Native Converter (`.STR → .AVI` & `.XA → .WAV`)
- **`.STR → .AVI` Video Converter**: Natively decodes PlayStation MDEC `.STR` videos (both 2352-byte raw CD sectors and 2336-byte Form 2 sectors via a zero-copy streaming sector wrapper) along with synchronized XA-ADPCM audio into standard `.AVI` files (MJPEG, MPEG-4, or lossless FFV1 video + 16-bit PCM audio).
- **`.XA → .WAV` Audio Converter**: Dedicated native PlayStation CD-XA ADPCM decoder supporting 2352B, 2336B, RIFF-CDXA containers, and `.STR` audio tracks (4-bit/8-bit, 18.9/37.8 kHz, mono/stereo, auto-detect or manual XA File/Channel selection) outputting lossless 16-bit PCM `.WAV`.

### 📱 Android Application Capabilities
- **Direct JNI Integration**: True re-entrant C encoding & conversion loops reporting genuine sector, frame, byte, and speed progress via JNI callbacks with clean cancellation.
- **Storage Access Framework (SAF)**: Full read/write support across internal storage, SD cards, and USB OTG drives without broad storage permissions.
- **Foreground Processing Service**: Background processing with live notification progress so encodes and conversions complete even if the screen turns off.
- **Interactive Telemetry Console**: Real-time logcat and native diagnostic streaming directly inside the Material 3 UI with one-tap log copy.
- **Adaptive Layout**: Mobile-first design supporting Android phones, foldables, and tablets.

---

## Android Compatibility

| Specification | Version | Notes |
| :--- | :--- | :--- |
| **Minimum SDK** | **23** (Android 6.0 Marshmallow) | Supported by the FFmpeg cross-compilation pipeline |
| **Target SDK** | **28** (Android 9.0 Pie) | Tuned for stable background service execution |
| **Compile SDK** | **36** (Android 16 DP) | Built with latest Android toolchain and AGP 9.1+ |
| **Supported ABIs** | `arm64-v8a`, `armeabi-v7a`, `x86_64` | Native 64-bit and 32-bit CPU architectures |

---

## GitHub Actions Workflows

This repository provides two production CI workflows in `.github/workflows/`:

### 1. `build-android.yml` (Android App CI)
- Automatically checks out the repository and configures JDK 21, Android SDK cmdline-tools, and NDK r26d (`26.1.10909125`).
- Executes JVM Unit and Robolectric tests pinned to API 34.
- Compiles the native CMake targets (`libpsxavenc.so` linking `libffmpeg.so`).
- Assembles both `assembleDebug` and `assembleRelease` APKs.
- Verifies native library packaging for all architectures in the resulting APKs.
- Automatically publishes a GitHub Release containing both `psxavenc-hd-debug.apk`, `psxavenc-hd-release.apk`, and `SHA256SUMS.txt` on tag pushes, branch pushes, or manual dispatch.
- Supports `workflow_dispatch` inputs for `min_sdk` (default: 23), `target_sdk` (default: 28), and optional `release_tag`.

### 2. `build-ffmpeg.yml` (FFmpeg Cross-Compilation)
- Cross-compiles upstream FFmpeg 7.x (`libavformat`, `libavcodec`, `libavutil`, `libswresample`, `libswscale`) for Android NDK targeting API 23+.
- Parallel build matrix across `arm64-v8a`, `armeabi-v7a`, and `x86_64`.
- Stages unversioned runtime `.so` files into `app/src/main/jniLibs/<abi>/` and headers into `app/src/main/cpp/ffmpeg/<abi>/`.
- Bundles individual ABI archives and generates an aggregated `ffmpeg-android-all-abis.tar.gz` artifact.

---

## Building from Source

### Prerequisites
- JDK 21+
- Android SDK (with NDK `26.1.10909125` and CMake `3.22.1` installed)
- Host tools: `curl`, `tar`, `make`, `pkg-config`, `yasm` or `nasm`

### 1. Cross-Compile FFmpeg (Optional if using bundled prebuilts)
```bash
export ANDROID_NDK_HOME="/path/to/android-sdk/ndk/26.1.10909125"
chmod +x scripts/build_ffmpeg_android.sh
./scripts/build_ffmpeg_android.sh
```

### 2. Build Debug APK
```bash
chmod +x gradlew
./gradlew :app:assembleDebug
```
The compiled APK will be generated at:
`app/build/outputs/apk/debug/app-debug.apk`

### 3. Build Release APK
```bash
./gradlew :app:assembleRelease -PminSdk=23 -PtargetSdk=28
```
The compiled APK will be generated at:
`app/build/outputs/apk/release/app-release.apk`

### 4. Run Tests
```bash
./gradlew :app:testDebugUnitTest
```

---

## Native Architecture & File Structure

```
psxavenc-android/
├── .github/workflows/
│   ├── build-android.yml         # CI workflow for APK testing and compilation
│   └── build-ffmpeg.yml          # CI workflow for NDK FFmpeg cross-compilation
├── app/
│   ├── src/main/
│   │   ├── cpp/
│   │   │   ├── CMakeLists.txt     # Android CMake build definition
│   │   │   ├── psxavenc_jni.c     # JNI bridge with progress callbacks & cancellation
│   │   │   ├── libpsxav/          # ADPCM & CD-ROM EDC checksum engine
│   │   │   │   ├── libpsxav.h
│   │   │   │   ├── adpcm.c
│   │   │   │   └── cdrom.c
│   │   │   └── psxavenc/          # MDEC DCT encoder & format multiplexers
│   │   │       ├── common.h
│   │   │       ├── cdrom.c
│   │   │       ├── decoding.c
│   │   │       ├── filefmt.c
│   │   │       ├── mdec.c
│   │   │       └── psxavenc.c
│   │   ├── java/com/example/      # Kotlin Jetpack Compose Android UI
│   │   │   ├── MainActivity.kt
│   │   │   ├── native/            # JNI wrapper class PsxAvEncNative
│   │   │   ├── model/             # Format enums & encoder parameters
│   │   │   ├── service/           # Foreground encoding service & notifications
│   │   │   ├── viewmodel/         # State management & live telemetry
│   │   │   └── ui/                # Material 3 Compose screens & parameter cards
│   │   └── res/                   # Drawables, mipmaps, and adaptive icons
│   └── build.gradle.kts           # App module configuration
└── scripts/
    └── build_ffmpeg_android.sh    # Standalone NDK FFmpeg cross-compilation script
```

---

## License

This project is licensed under the **GNU General Public License v2.0 or later** ([GPL-2.0-or-later](LICENSE)), consistent with the upstream `psxavenc` and `psxavenc-hd` projects.
