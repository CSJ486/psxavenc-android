---
name: "7. ⚡ Performance & Encoding Speed Issue"
about: Report slow encoding speeds, high CPU/thermal usage, or multi-threading bottlenecks.
title: "[PERF]: "
labels: ["performance", "speed"]
assignees: []
---

### Performance Issue Description
Describe the performance bottleneck (e.g. encode speed dropping below 1×, UI freezing during high-resolution MDEC encoding, thread starvation).

### Engine Used
- [ ] `psxavenc` (`libpsxavenc.so`)
- [ ] `psxavenc-hd` (`libpsxavenc_hd.so`)
- [ ] `jPSXdec` (Pure Java)

### Multi-Threading & Acceleration Settings
- **Turbo Multi-Core**: [ ] Enabled (Auto threads) / [ ] Disabled (1 thread)
- **Target Resolution**: (e.g. 320×240, 720×416, 1280×768)
- **Target Format**: (e.g. `str`, `str2cd`, `sbs2`)

### Telemetry Benchmarks
- **Reported Speed (FPS)**: (e.g. 12.5 fps)
- **Reported Multiplier**: (e.g. 0.83×)
- **Total Duration / Elapsed**: (e.g. 1m video took 3m)
- **Device CPU / SoC**: (e.g. Snapdragon 8 Gen 2, Tensor G3, Dimensity 9200)

### CPU / Thermal Behavior
- [ ] Device became noticeably warm / thermal throttled
- [ ] App UI became unresponsive
- [ ] Memory usage ballooned

### Log Snippets
Paste relevant speed/benchmark entries from the Telemetry Console tab.
