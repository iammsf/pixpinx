# FanPin

面向 Linux 桌面的原生 **C++20 / Qt6** 一体化截图、贴图、滚动长截图、离线 OCR、二维码识别与区域录屏工具。零 Python、零 Electron、零运行时解释器依赖，编译为单一原生 ELF 可执行文件。

> 灵感来源于 **[PixPin](https://pixpin.com/zh-hans/)**，本项目为独立开源实现，与 PixPin 官方无隶属关系。

> **环境与更新说明（2026-12-21）**
>
> 项目最初基于原生 X11 API 开发（`libX11`、`libXtst`、`libXcomposite`、`libXfixes` 以及 FFmpeg `x11grab`）。目前 **已初步支持 Wayland，缺少充分测试可能存在未知问题，欢迎提 issues**（[GitHub Issues](https://github.com/iammsf/fanpin/issues)）。

> **博客详细介绍与踩坑记录**：[Linux 下终于有了顺手的截图贴图录屏神器：FanPin 正式开源](https://boke.masi.fan/posts/pixpinx-native-opensource)

## 功能演示

### 1. 智能截图与标注（`Ctrl+1`）

![智能截图与标注演示](https://boke.masi.fan/uploads/2026/12/pixpinx-demo1-capture-annotate.gif)

### 2. 桌面置顶贴图（`Ctrl+2`）

![桌面置顶贴图演示](https://boke.masi.fan/uploads/2026/12/pixpinx-demo2-pin-window.gif)

### 3. 离线 PP-OCRv4 文字识别（`Ctrl+Shift+O`）

![离线 PP-OCRv4 识别演示](https://boke.masi.fan/uploads/2026/12/pixpinx-demo3-ocr-ppocrv4.gif)

### 4. 区域录屏与红框避让（`Ctrl+Shift+R`）

![区域录屏与红框避让演示](https://boke.masi.fan/uploads/2026/12/pixpinx-demo4-screen-recorder.gif)

### 深浅色设置界面总览

![深浅色设置界面总览](https://boke.masi.fan/uploads/2026/12/pixpinx-settings-overview.png)

## 致谢

- 感谢 **Linux** 没有好用的截图工具，逼得我不得不自己搞一个出来。
- 感谢 **[PixPin](https://pixpin.com/zh-hans/)** 提供了功能和界面参考。
- 最主要的是感谢 **Gemini 宝贝** 仅用了几小时就搭起来了框架，作者用了几周逐渐把所有功能完善。

## 核心功能

- **智能截图（默认 `Ctrl+1`）**
  - 多显示器 X11 虚拟桌面无缝捕获、EWMH 窗口自动高亮识别。
  - 按 `Tab` 可在 **X11 窗口探测** 与 **`VisualUiDetector` 视觉 UI 元素探测** 之间切换（识别浏览器标签页、卡片、按钮、输入框等局部区域）。
  - 11×11 像素放大镜与取色器（HEX / RGB / HSL，`Shift` 切换格式，`C` 复制色值）。
  - 矢量标注、涂抹式全局网格真均值马赛克画笔与完整撤销/重做栈。
- **悬浮贴图（默认 `Ctrl+2` 或截图后 `Ctrl+T`）**
  - 支持图片、纯文本卡片、色值卡片置顶悬浮。
  - 滚轮缩放、`Ctrl+滚轮` 调节透明度、`1/2` 旋转、`3/4` 翻转、`0` 还原。
  - **默认关闭后台自动 OCR 与拖选复制**，避免贴图时意外覆盖剪贴板；需要时按 `E` 或通过右键菜单手动触发识别。
- **离线 PP-OCRv4 文字识别（默认 `Ctrl+Shift+O`）**
  - 基于 **ONNX Runtime** 原生 C++ 推理 **PaddleOCR PP-OCRv4**（`ch_PP-OCRv4_det_infer.onnx` + `ch_PP-OCRv4_rec_infer.onnx`），全程本地离线，不依赖 Tesseract 或 Python。
- **原生多二维码解析（`Q`）**
  - 基于 `libzbar` 离线识别截图或选区内的二维码。
- **滚动长截图（默认 `Ctrl+Shift+L` 或选区按 `L`）**
  - 基于 **`XComposite`** 分层抓图，直接读取底层窗口 pixmap 并排除自身悬浮窗，零闪烁拼接。
  - 灰度模板匹配无缝拼接（支持纵向/横向），`A` 键通过 `XTest` 模拟自动滚动，`J/K` 前后裁剪。
- **区域屏幕录制（默认 `Ctrl+Shift+R` 或选区按 `R`）**
  - 基于 FFmpeg `x11grab` 原生录制（POSIX `fork/execvp/pipe/waitpid`，启动后屏蔽 `SIGPIPE`）。
  - 支持 **MP4 (H.264)**、**GIF**、**WebP**、**MKV** 以及可选 PulseAudio/PipeWire 音频。
  - 红框外扩 4px 并启用 `BypassWindowManagerHint` 防止窗口管理器把边框挤入录制区，控制条自动避让。
- **界面与热键体验**
  - 跟随系统深色/浅色主题切换，矢量图标通过 `.qrc` 内置到可执行文件中。
  - 设置页 `HotkeyEdit` 使用 `Qt::ClickFocus`（仅显式点击后才录按键），对话框关闭时通过 `QDialog::finished` 自动恢复全局热键。

## 默认快捷键

| 快捷键 | 功能 |
| :--- | :--- |
| `Ctrl+1` | 触发智能截图 |
| `Ctrl+2` | 剪贴板贴图 |
| `Ctrl+Shift+R` | 启动/停止区域录屏 |
| `Ctrl+Shift+O` | 框选区域离线 OCR |
| `Ctrl+Shift+L` | 框选区域滚动长截图 |
| `Q` | 二维码识别 |

## 依赖说明

**Debian / Ubuntu (X11)** 所需系统包：

```bash
sudo apt-get install -y \
  build-essential cmake ninja-build pkg-config curl \
  qt6-base-dev libx11-dev libxtst-dev libxcomposite-dev libxfixes-dev \
  ffmpeg pulseaudio-utils libzbar-dev
```

- **ONNX Runtime (`v1.19.2`)**：可选但推荐，开启后启用 PP-OCRv4 C++ 离线 OCR。
- **ZBar (`libzbar-dev`)**：可选，开启后启用离线二维码识别。
- **XComposite (`libxcomposite-dev`)**：可选，开启后启用无闪烁分层长截图。

## ONNX 模型下载与放置（不提交到 Git）

本仓库**不包含**任何 `.onnx` 模型权重或预编译 `libonnxruntime.so`。你可以直接运行 `./build_and_install.sh` 自动下载，或手动下载并放到 `~/.local/share/pixpinx/models/`：

- `ch_PP-OCRv4_det_infer.onnx`：检测模型（如 `https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_det_infer.onnx`）
- `ch_PP-OCRv4_rec_infer.onnx`：识别模型（如 `https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_rec_infer.onnx`）
- `ppocr_keys_v1.txt`：字典文件（`https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/main/ppocr/utils/ppocr_keys_v1.txt`）

ONNX Runtime Linux x64 预编译包（`onnxruntime-linux-x64-1.19.2.tgz`）可从 [Microsoft ONNX Runtime Releases](https://github.com/microsoft/onnxruntime/releases/tag/v1.19.2) 下载并解压到 `~/.local/share/pixpinx/onnxruntime/`。

## 构建与安装

### 方式一：一键脚本（推荐）

自动检查依赖、下载 ONNX Runtime 与 PP-OCRv4 模型、Release 编译、运行单元测试并安装到 `~/.local/bin/pixpinx`（同时配置桌面入口与 XDG 开机自启）：

```bash
chmod +x build_and_install.sh
./build_and_install.sh
```

### 方式二：手动 CMake 构建

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="${HOME}/.local" \
  -DONNXRUNTIME_ROOT="${HOME}/.local/share/pixpinx/onnxruntime"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build
```

> 若暂不安装 ONNX Runtime，可直接省略 `-DONNXRUNTIME_ROOT`，CMake 会自动以无 ORT 模式完成编译。

### 常用命令行参数

```bash
pixpinx                 # 启动后台托盘常驻进程
pixpinx --capture       # 立即触发截图
pixpinx --pin           # 剪贴板贴图
pixpinx --record        # 框选区域录屏
pixpinx --ocr           # 框选区域离线 OCR
pixpinx --long-capture  # 框选区域滚动长截图
pixpinx --settings      # 打开设置
pixpinx --quit          # 优雅退出
```

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
