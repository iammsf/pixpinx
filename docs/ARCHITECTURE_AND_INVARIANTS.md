# Architecture & Invariants — FanPin

- **Version**: `1.0.0` (`CMakeLists.txt`: `project(FanPin VERSION 1.0.0 LANGUAGES CXX)`)
- **Stack**: Native C++20 / Qt6 (`fanpin`), optional ONNX Runtime `1.19.2` (PP-OCRv4), `libzbar`, `ffmpeg`, dual X11 + KDE Plasma 6 Wayland backend

## Core Invariants

1. **KDE Plasma 6 Wayland capture contract**
   - When `isWaylandRuntime()` is true, capture frames via **`org.kde.KWin.ScreenShot2`** (`/org/kde/KWin/ScreenShot2`, `CaptureArea` with `native-resolution: true`) converted to raw BGRA (`QImage::Format_ARGB32`) and piped to **`ffmpeg` (`pipe:0`)**.
   - **Never** use `x11grab` when `isWaylandRuntime()` is true.
   - Note: KWin `ScreenShot2` authorization requires launching FanPin via its application menu / desktop entry rather than an unauthorized terminal (`NoAuthorized` error).

2. **Single global logical `QRect` coordinate contract**
   - Pass logical `QRect` directly to KWin `CaptureArea` with `native-resolution: true` so KWin applies the compositor's true fractional scale (e.g., **`1.3`**).
   - **Why**: Qt 6 may report integer `QScreen::devicePixelRatio()` = `2.0` on fractional-scaled Wayland displays. **Never** mix physical pixels with `QScreen::devicePixelRatio()`.
   - `src/capture/stitcher.cpp` normalizes stitched frames to `QImage::Format_RGB888` with `devicePixelRatio = 1.0`.

3. **Click-through dashed overlays & Wayland masked host placement**
   - Both `RecordingRegionFrame` (`src/recorder/recorder_overlay.cpp`) and `LongCaptureBorderFrame` (`src/capture/long_capture.cpp`) use:
     - `Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus`
     - `Qt::WA_TransparentForMouseEvents` and a **hollow 4-strip `QRegion` mask** strictly covering the perimeter around the region (never covering the interior or rest of the screen), so pointer and `ydotool` wheel events always reach the underlying window even if KWin ignores `WindowTransparentForInput` on `showFullScreen()` overlays.
     - `showFullScreen()` on Wayland with dashed strokes outset by `4px` (`adjusted(-4, -4, 4, 4)`) so the inner edge stays `>= 3px` strictly outside the captured pixels at `1.3x` fractional scaling.
   - Because KWin Wayland ignores `QWidget::move()` on regular top-level windows, both `LongCaptureSession` and `RecordingSessionBar` are hosted inside a transparent `showFullScreen()` `waylandHost_` masked strictly to the child panel's geometry (`setMask(QRegion(geometry()))`).
     - `LongCaptureSession` uses a fixed `284px` width with `statusLbl_->setWordWrap(true)`, `resizeEvent()` mask syncing, and picks whichever horizontal side (`left` vs `right`) has **more available margin** inside `screen->availableGeometry()` (falling back to `below`/`above`, `14px` gap), preventing right-edge clipping and recursive hall-of-mirrors self-capture. If even the compact toolbar cannot fit outside `region_`, `placedOutside_` is `false` and auto-scroll hides the host and re-seeds frame 1 cleanly.
     - Note on Wayland auto-scroll: because `ydotoold` uses relative `EV_REL` and `QCursor::setPos()` is a no-op on Wayland, wheel events (`ydotool mousemove -w -- 0 -<steps>`) route to the window under the live pointer; the pointer must be inside the blue dashed region (pressing keyboard `A` while hovering inside Chrome sends wheel events directly into Chrome). If 3 consecutive steps stay static at `frameCount() <= 1`, auto-scroll stops with an actionable prompt.
     - `RecordingSessionBar` docks strictly outside `logicalRegion_` (`below centered → above centered → right → left`, `14px` gap) and supports smooth dragging inside `waylandHost_`.

4. **Bounded non-blocking `ScreenShot2` & fail-safe recorder shutdown**
   - `captureKWinFrameBgra()` (`src/recorder/screen_recorder.cpp`) and `captureViaKWinScreenShot2()` (`src/core/platform.cpp`) use `O_NONBLOCK` pipes, `poll()` timeouts, and bounded `QDBusPendingCall` waits (`1500ms`–`3000ms`), aborting immediately when `stopCapture_` is set.
   - `writeAllBytes()` uses `O_NONBLOCK` + `poll(POLLOUT)` so a stalled `ffmpeg` stdin pipe can never deadlock `captureThread_.join()`.
   - `RecordingSessionBar` uses `finishAndDestroy()` (emitting `sessionFinished()` and deleting even when the control bar is hidden on near-fullscreen recordings), runs `cancelRecording()` off the UI thread, and arms a `12s` `forceCleanup()` watchdog on `stopAndSave()` so `recordGate_` and `RecordingRegionFrame` can never leak.
   - `gracefulTerminate()` / `forceCleanup()` signal the entire FFmpeg process group (`-pid`).

5. **`Ctrl+2` pin safety contract**
   - Default config (`src/core/config.h`): `pin = "Ctrl+2"`.
   - Background auto-OCR and drag-select copy remain **disabled by default** on pinned windows so pinning never silently overwrites the clipboard (trigger OCR manually via `E` or context menu).

## Build, `ctest` & Smoke Test Checklist

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="${HOME}/.local" \
  -DONNXRUNTIME_ROOT="${HOME}/.local/share/fanpin/onnxruntime"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

- Test suite (`tests/test_core.cpp`, target `fanpin_core_tests`): reliability, config/recovery, clipboard/hotkeys, annotations/OCR parser, stitcher, recorder/theme, QR decoder, and platform dual-backend probe.
- Smoke test on Wayland: launch via desktop entry → verify `Ctrl+1` region capture (no black screen / jitter), `Ctrl+Shift+R` recording overlay + MP4 output, `Ctrl+Shift+L` long capture stitch, and `Ctrl+2` clipboard pin.
