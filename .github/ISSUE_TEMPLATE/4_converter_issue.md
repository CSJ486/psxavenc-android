---
name: "4. 🔄 Converter Pipeline Issue"
about: Report issues with .STR → .AVI video conversion or .XA → .WAV audio decoding.
title: "[CONVERTER]: "
labels: ["converter", "decoding"]
assignees: []
---

### Converter Mode
- [ ] `.STR → .AVI` Video Converter
- [ ] `.XA → .WAV` Audio Converter

### Issue Description
A clear and concise description of what went wrong during decoding/conversion (e.g. video freezes midway, audio out of sync, unsupported STR subheader, distorted PCM WAV output).

### Input File Characteristics
- **File Extension**: (e.g. `.str`, `.sbs`, `.xa`, `.vag`)
- **Origin**: (e.g. Commercial PS1 game disc, homebrew demo, psxavenc output)
- **Sector Size**: (e.g. 2352B raw CD, 2336B Form 2, 2048B Mode 1, RIFF-CDXA)
- **Audio Stream**: (Stereo/Mono, 37.8 kHz/18.9 kHz, 4-bit/8-bit)

### Converter Configuration
- **AVI Video Codec**: [ ] MJPEG / [ ] MPEG-4 / [ ] FFV1
- **Quality Scale**: (2–15)
- **Audio Output Rate**: [ ] 48 kHz (HQ) / [ ] 44.1 kHz (CD) / [ ] Native PS1
- **WAV Bit Depth**: [ ] 16-bit PCM / [ ] 24-bit Studio

### Telemetry Logs
```text
Paste logs from the Telemetry Console tab here.
```

### Expected vs Actual Output
What happened and what should have happened.
