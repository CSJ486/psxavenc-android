---
name: "3. 🎵 Audio Encoding & ADPCM Issue"
about: Report CD-XA, SPU, or VAG issues such as audio clicks, incorrect loops, pitch shifts, or interleave noise.
title: "[AUDIO]: "
labels: ["audio", "adpcm"]
assignees: []
---

### Audio Issue Description
Describe the issue observed in the resulting PS1 audio file (e.g. popping at loop boundaries, pitch distortion, static, channel phase mismatch).

### Engine Used
- [ ] `psxavenc` (`libpsxavenc.so`)
- [ ] `psxavenc-hd` (`libpsxavenc_hd.so`)
- [ ] `jPSXdec` (Pure Java)

### Format & Settings
- **Audio Format**: [ ] `xa` / [ ] `xacd` / [ ] `vag` / [ ] `vagi` / [ ] `spu` / [ ] `spui` / [ ] STR audio track
- **Sample Rate**: (e.g. 18,900 Hz, 37,800 Hz, 22,050 Hz, 44,100 Hz)
- **Bit Depth**: (4-bit or 8-bit)
- **Channels**: (1 mono, 2 stereo, or interleaved N channels)
- **Interleave**: (bytes, default 8192)
- **Loop Handling**: (Auto, Manual at ms, End marker -L, Disabled -n, Skip dummy -D)

### Playback Environment
- [ ] Software Emulator (DuckStation, Mednafen, PCSX-Redux, ePSXe)
- [ ] PS1 Game Audio Tool (jPSXdec, PSound, VGMTrans)
- [ ] Real PlayStation Hardware (UniROM, PSIO, XStation, real disc)

### Console Log & Steps
Paste any relevant output logs or reproduction steps here.
