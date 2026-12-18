---
name: "8. 📱 Device, ABI & Android Compatibility"
about: Report issues on specific Android versions, architectures (arm64, armv7, x86_64), or SAF storage.
title: "[DEVICE]: "
labels: ["device-compatibility", "android"]
assignees: []
---

### Device & Architecture
- **Device Model**: (e.g. Xiaomi Pad 6, Samsung Galaxy Tab S9, Google Pixel Fold)
- **CPU Architecture**: [ ] `arm64-v8a` / [ ] `armeabi-v7a` / [ ] `x86_64`
- **Android Version**: (e.g. Android 8.0, 10, 12, 13, 14, 15)
- **Form Factor**: [ ] Standard Phone / [ ] Foldable / [ ] Tablet / [ ] Chromebook / [ ] Android TV

### Compatibility Issue Category
- [ ] Native `.so` library failed to load (`UnsatisfiedLinkError`)
- [ ] Storage Access Framework (SAF) file picker or tree permission failure
- [ ] Foreground notification service termination by battery optimization
- [ ] Responsive UI layout / window size class issue
- [ ] File creation error on external SD card or USB OTG drive

### Steps to Reproduce
1. Launch app on device
2. ...
3. Observe unexpected failure

### Error Logs / Stack Trace
```text
Paste logcat output or Telemetry Console logs here.
```

### Additional Context
Any vendor-specific OS skin or restrictions (e.g. MIUI/HyperOS battery restrictions, Samsung Knox, One UI permissions).
