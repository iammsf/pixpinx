# AGENTS.md — FanPin

Mandatory workflow before making any change to this repository:

1. **Read documentation first**: Review `docs/ARCHITECTURE_AND_INVARIANTS.md` and `README.md` before editing capture, recording, overlay, or coordinate logic.
2. **Verify no regression against invariants**:
   - On KDE Plasma 6 Wayland (`isWaylandRuntime()`), capture frames via **`org.kde.KWin.ScreenShot2`** raw BGRA piped to **`ffmpeg`** (`pipe:0`), never `x11grab`.
   - Maintain a **single global logical `QRect` coordinate contract**: pass logical coordinates directly to KWin `CaptureArea` (`native-resolution: true`); never mix physical pixels with `QScreen::devicePixelRatio()` (Qt 6 may report integer `2.0` while KWin uses fractional `1.3`).
   - Keep `showFullScreen()` click-through dashed overlays (`Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus`) for recording and long capture on Wayland.
   - Keep `Ctrl+2` pin behavior safe (no unprompted background OCR or clipboard overwrite).
3. **Run tests & build**:
   - Build via CMake/Ninja (`cmake --build build --parallel`) or `./build_and_install.sh`.
   - Run `ctest --test-dir build --output-on-failure` and perform a quick Wayland capture/record smoke test.
   - Do **not** run `git push` unless explicitly requested.
4. **Update `CHANGELOG.md`**: Record the date, modified subsystems, and test results before delivering.
