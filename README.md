# PSXAVEnc for Android

[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL%202.0%2B-blue.svg)](LICENSE)
[![Android Min SDK](https://img.shields.io/badge/Min%20SDK-23-brightgreen.svg)]()
[![Android Target SDK](https://img.shields.io/badge/Target%20SDK-28-orange.svg)]()
[![Android Compile SDK](https://img.shields.io/badge/Compile%20SDK-36-blue.svg)]()

An open-source Android port and modern Jetpack Compose application integrating three PlayStation 1 encoding engines:
1. **psxavenc** (standard native engine): Forked from [WonderfulToolchain/psxavenc](https://github.com/WonderfulToolchain/psxavenc). Packages `libpsxavenc.so` with multi-threaded decoding, NEON DCT acceleration, crisp quantization (q1–q4), and compact file size optimizations.
2. **psxavenc-hd** (high-definition native engine): Forked from [ggieggie/psxavenc-hd](https://github.com/ggieggie/psxavenc-hd). Packages `libpsxavenc_hd.so` for whole-frame MDEC encoding (`str2`, `str2cd`, `sbs2`) with parallel DCT worker pools delivering 5×+ encoding speeds up to 1280×768 resolution.
3. **jPSXdec** (pure-Java engine): Ported from [m35/jpsxdec](https://github.com/m35/jpsxdec). 100% pure Java implementation with zero JNI dependencies, supporting all 13 PS1 formats, parallel macroblock FDCT, and CD-ROM Mode 2 ECC/EDC recalculation.

---
## Build use

This app was building using **Gemini 4 Hydrogen** from Google AI Studio.
---

## Supported Engines

The app includes an **Engine Chooser** on the Encode tab allowing instantaneous switching between:

| Engine | Binary | Source / Lineage | Description |
| :--- | :--- | :--- | :--- |
| **psxavenc** | `libpsxavenc.so` | [WonderfulToolchain/psxavenc](https://github.com/WonderfulToolchain/psxavenc) | Standard upstream C engine. Optimized for genuine CD-ROM bitrate budgets, high-detail q1–q4 quantization, perceptual noise tuning, and multi-core decoding. |
| **psxavenc-hd** | `libpsxavenc_hd.so` | [ggieggie/psxavenc-hd](https://github.com/ggieggie/psxavenc-hd) | High-definition whole-frame C engine. Eliminates per-sector bottlenecks to encode complete MDEC frames at once. Uses parallel NEON DCT worker pools for 5×+ faster conversion. |
| **jPSXdec** | Pure Java | [m35/jpsxdec](https://github.com/m35/jpsxdec) | 100% pure Java port of jPSXdec. Zero native JNI requirements. Implements MDEC BS v2/v3/v3dc, XA/SPU ADPCM, interleaved VAGi, and Mode 2 Form 1/2 ECC/EDC generation. |

---

## Supported Output Formats

All 13 PS1 video and audio output formats from upstream `psxavenc` are supported:

| Format | Output Type | Video Codec | Audio Codec | Sector Size | Typical Use Case |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `str2cd` | HD STR Video | MDEC BS v2/v3/v3dc | XA-ADPCM | 2352 bytes | HD Full-Motion Video (Raw CD disc images) |
| `str2` | HD STR Video | MDEC BS v2/v3/v3dc | XA-ADPCM | 2336 bytes | HD Full-Motion Video (Form 2 filesystem ISOs) |
| `strcd` | Standard STR Video | MDEC BS v2/v3/v3dc | XA-ADPCM | 2352 bytes | Standard CD-ROM FMV (Raw CD sectors) |
| `str` | Standard STR Video | MDEC BS v2/v3/v3dc | XA-ADPCM | 2336 bytes | Standard CD-ROM FMV (Form 2 sectors) |
| `strv` | Video Only | MDEC BS v2/v3/v3dc | None | 2048 bytes | CD-ROM Mode 1 video stream (no audio) |
| `sbs2` | HD BS Stream | MDEC BS v2/v3/v3dc | None | Aligned / Variable | Concatenated HD BS video frames |
| `sbs` | Standard BS Stream | MDEC BS v2/v3/v3dc | None | Aligned frames | Konami System 573 arcade FMV stream |
| `xa` | CD-XA Audio | None | XA-ADPCM (1–2 ch) | 2336 bytes | PS1 Form 2 background audio on ISO |
| `xacd` | CD-XA Audio | None | XA-ADPCM (1–2 ch) | 2352 bytes | PS1 Raw CD background audio tracks |
| `spu` | Raw SPU Audio | None | SPU-ADPCM (1 ch) | 16 bytes/block | Headerless Sound RAM (SPU) sound FX |
| `vag` | Standard VAG | None | SPU-ADPCM (1 ch) | 48-byte header | PS1 game dialogue and sound effects |
| `spui` | Interleaved SPU | None | SPU-ADPCM (1–24 ch) | Interleaved | Multi-channel sound bank streams |
| `vagi` | Interleaved VAG | None | SPU-ADPCM (1–24 ch) | Padded header | Multi-track stereo/surround game music |

---

## Core Features & Enhancements

### 🎬 Video Encoding & Quality Optimization
- **No Blocky Compression**: Low-quality `q=8` presets have been replaced with crisp quantization (`q1` Ultra Crisp, `q2` Balanced, `q3` Compact, `q1–q4` Smart VBR) to ensure video output stays sharp and block-free.
- **Perceptual Video Tune**:
  - `Balanced`: Smart noise trim reducing file sizes while maintaining pristine edges.
  - `Crisp`: Full high-frequency retention for maximum sharpness and texture fidelity.
  - `Compact`: Perceptual high-frequency pruning for smallest file sizes.
- **Bitrate & MB/min Budget Advisor**: Real-time bitrate calculation indicating estimated MB/minute and kbps before encoding. Includes a one-tap **"Fit 320×240"** chip when standard CD-ROM formats exceed safe sector budgets.
- **Turbo Multi-Core**: Toggles NEON SIMD and parallel DCT worker pools (up to 4 CPU threads) for zero-lag encoding.
- **MDEC Bitstream Codecs**: Support for standard BS v2, space-saving BS v3, and maximum-ratio BS v3dc.
- **Resolution & Aspect Control**: Presets for 320×240, 320×176, 512×288, 640×368, 720×416 (MDEC safe limit), and up to 1280×768 (HD whole-frame). Option to preserve or stretch aspect ratio (`-I`).
- **CD Speed & Interleave**: 1× (75 sectors/sec) and 2× (150 sectors/sec) CD-ROM playback speed synchronization with configurable trailing audio (`-X`).

### 🎵 Audio Encoding
- **PlayStation Audio Engines**: Real hardware SPU-ADPCM and CD-XA ADPCM encoders with high-precision filter prediction.
- **Sample Rate Flexibility**: 18,900 Hz, 37,800 Hz, 22,050 Hz, 44,100 Hz, or custom frequencies.
- **Bit Depths**: Standard 4-bit and high-fidelity 8-bit ADPCM.
- **Loop Points**: Manual loop offset (`-l ms`), full loop flag (`-L`), no loop (`-n`), and optional leading silent block removal (`-D`).

### 🔄 Native Converter (`.STR → .AVI` & `.XA → .WAV`)
- **`.STR → .AVI` Video Converter**: Natively demuxes PlayStation MDEC `.STR` video streams (2352-byte raw CD sectors or 2336-byte Form 2 sectors) with synchronized Kaiser-sinc resampled XA audio into standard `.AVI` containers (MJPEG, MPEG-4, or lossless FFV1).
- **`.XA → .WAV` Audio Converter**: Dedicated PlayStation CD-XA ADPCM decoder supporting 2352B, 2336B, RIFF-CDXA containers, and `.STR` audio tracks (4-bit/8-bit, 18.9/37.8 kHz, mono/stereo) outputting 16-bit or 24-bit PCM `.WAV`.

### ⚡ Batch Processing Queue
- Queue multiple video or audio files sequentially.
- Select a target output folder using Android's Storage Access Framework (SAF).
- Real-time per-item status tracking (Pending, Encoding, Completed, Failed, Cancelled) with automatic collision-free file naming.
- Retry failed items with a single tap.

### 📊 Live Telemetry Console
- **Live Metrics**: Progress percentage, current/total frames, encoding speed (FPS and realtime multiplier), live output bitrate (kbps / Mbps), stream position, elapsed time, estimated time remaining (ETA), and average quantization scale.
- **Native Console Log**: Real-time diagnostic stream from PSXAVEnc, CD-XA decoders, and FFmpeg with clear and copy capabilities.

---

## Android Compatibility

| Specification | Version | Notes |
| :--- | :--- | :--- |
| **Minimum SDK** | **23** (Android 6.0 Marshmallow) | Supported by FFmpeg cross-compilation pipeline |
| **Target SDK** | **28** (Android 9.0 Pie) | Tuned for stable foreground service execution |
| **Compile SDK** | **36** (Android 16 DP) | Built with latest Android Gradle Plugin (AGP) toolchain |
| **Supported ABIs** | `arm64-v8a`, `armeabi-v7a`, `x86_64` | Native 64-bit and 32-bit CPU architectures |

---

## Building from Source

### Prerequisites
- JDK 21+
- Android SDK (with NDK `26.1.10909125` and CMake `3.22.1` installed)
- Host build tools: `curl`, `tar`, `make`, `pkg-config`, `yasm` or `nasm`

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
The compiled APK will be at:
`app/build/outputs/apk/debug/app-debug.apk`

### 3. Build Release APK
```bash
./gradlew :app:assembleRelease -PminSdk=23 -PtargetSdk=28
```
The compiled APK will be at:
`app/build/outputs/apk/release/app-release.apk`

### 4. Run Unit Tests
```bash
./gradlew :app:testDebugUnitTest --tests com.example.ExampleUnitTest
```

---

## Project Structure

```
psxavenc-android/
├── .github/
│   ├── ISSUE_TEMPLATE/           # 8 structured GitHub issue templates + config.yml
│   └── workflows/
│       ├── build-android.yml     # APK compilation, test, and release workflow
│       └── build-ffmpeg.yml      # FFmpeg Android NDK cross-compilation workflow
├── app/
│   ├── src/main/
│   │   ├── cpp/
│   │   │   ├── CMakeLists.txt    # Dual CMake build: libpsxavenc & libpsxavenc_hd
│   │   │   ├── psxavenc_jni.c    # Unified JNI bridge with callbacks & cancellation
│   │   │   ├── psxavenc/         # Standard engine (WonderfulToolchain)
│   │   │   │   ├── common.h
│   │   │   │   ├── args.c / args.h
│   │   │   │   ├── decoding.c / decoding.h
│   │   │   │   ├── filefmt.c / filefmt.h
│   │   │   │   ├── mdec.c / mdec.h
│   │   │   │   ├── main.c
│   │   │   │   └── libpsxav/     # ADPCM & CD-ROM EDC checksum engine
│   │   │   └── psxavenc-hd/      # High-definition engine (ggieggie)
│   │   │       └── psxavenc/
│   │   │           ├── common.h
│   │   │           ├── decoding.c
│   │   │           ├── filefmt.c
│   │   │           ├── mdec.c
│   │   │           ├── psxavenc.c
│   │   │           └── libpsxav/
│   │   ├── java/com/example/
│   │   │   ├── MainActivity.kt   # Jetpack Compose UI entry point
│   │   │   ├── jpsxdec/          # Pure-Java jPSXdec engine implementation
│   │   │   │   ├── JpsxdecEngineRunner.java
│   │   │   │   ├── JpsxdecMdecEncoder.java
│   │   │   │   ├── JpsxdecAdpcmEncoder.java
│   │   │   │   ├── JpsxdecMediaDecoder.java
│   │   │   │   ├── JpsxdecCdSectorBuilder.java
│   │   │   │   └── JpsxdecTables.java
│   │   │   ├── model/            # Encoder models, enums & configuration
│   │   │   ├── nativebridge/     # IPsxAvEncBridge, standard, HD, and Java bridges
│   │   │   ├── viewmodel/        # MainViewModel with telemetry & budget advisor
│   │   │   └── ui/               # M3 Compose cards, tab layout & themes
│   │   └── res/                  # M3 string resources, drawables & icons
│   └── build.gradle.kts          # Module configuration
└── scripts/
    └── build_ffmpeg_android.sh   # Standalone FFmpeg cross-compilation script
```

---

## Upstream References & Credits

- **WonderfulToolchain / psxavenc**: [https://github.com/WonderfulToolchain/psxavenc](https://github.com/WonderfulToolchain/psxavenc) — Original upstream psxavenc C audio/video encoder by Adrian "asie" Siekierka, Ben "GreaseMonkey" Russell, and spicyjpeg.
- **jPSXdec**: [https://github.com/m35/jpsxdec](https://github.com/m35/jpsxdec) — PlayStation 1 video, audio, and disc utility by Michael Sabin (m35).
- **psxavenc-hd**: [https://github.com/ggieggie/psxavenc-hd](https://github.com/ggieggie/psxavenc-hd) — High-definition whole-frame MDEC fork by ggieggie.

---

## License

This project is licensed under the **GNU General Public License v2.0 or later** ([GPL-2.0-or-later](LICENSE)), consistent with the upstream `psxavenc`, `psxavenc-hd`, and `jPSXdec` projects.
