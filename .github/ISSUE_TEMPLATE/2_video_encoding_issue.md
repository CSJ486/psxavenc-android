---
name: "2. 🎬 Video Encoding & Quality Issue"
about: Report MDEC artifacts, macroblocking, aspect ratio distortion, or bloated file size.
title: "[VIDEO]: "
labels: ["video", "quality"]
assignees: []
---

### Quality Issue Description
Describe the issue observed in the resulting PS1 video (e.g. macroblock distortion, color clipping, excessive file size, stutter on CD-ROM).

### Engine Used
- [ ] `psxavenc` (`libpsxavenc.so`)
- [ ] `psxavenc-hd` (`libpsxavenc_hd.so`)
- [ ] `jPSXdec` (Pure Java)

### Encoding Parameters
- **Video Format**: (e.g. `str`, `strcd`, `strv`, `str2`, `str2cd`, `sbs`, `sbs2`)
- **Resolution**: (e.g. 320×240, 512×288, 720×416, custom)
- **Frame Rate**: (e.g. 15 fps, 24 fps, 30 fps)
- **CD-ROM Speed**: (1× or 2×)
- **Video Quality Preset**: (Auto / High / Medium / Compact)
- **Video Tune Mode**: (Balanced / Crisp / Compact)
- **BS Codec**: (BS v2 / BS v3 / BS v3dc)
- **Input Media Info**: (Resolution, duration, original codec/container)

### Resulting Video Metrics
- **Output File Size**: (e.g. 35 MB)
- **Average Q-Scale Reported**: (e.g. 2.4)
- **Playback Environment**: (e.g. DuckStation, Mednafen, ePSXe, Real PS1 Hardware via CD-R/ODE)

### Visual Artifacts / Screenshots
Attach screenshot(s) or comparisons showing the visual issue.

### Additional Notes
Any additional details or context about the source video.
