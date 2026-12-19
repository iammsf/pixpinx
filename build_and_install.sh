#!/usr/bin/env bash
# PixPinX Native C++20/Qt6/X11 + PP-OCRv4 ONNX + ZBar QR Idempotent Build, Install & Auto-Restart Script
set -euo pipefail

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${APP_DIR}/build"
PREFIX="${HOME}/.local"
BIN_PATH="${PREFIX}/bin/pixpinx"
DATA_DIR="${HOME}/.local/share/pixpinx"
ORT_DIR="${DATA_DIR}/onnxruntime"
MODELS_DIR="${DATA_DIR}/models"
DESKTOP_DIR="${HOME}/.local/share/applications"
AUTOSTART_DIR="${HOME}/.config/autostart"
ORT_VER="1.19.2"

TMP_FILES=()
cleanup_tmp() {
    for f in "${TMP_FILES[@]:-}"; do
        [[ -n "${f}" && -e "${f}" ]] && rm -f "${f}" || true
    done
}
trap cleanup_tmp EXIT

echo "[PixPinX] 1/5 检查系统编译与运行依赖..."

APT_PACKAGES=(
    build-essential
    cmake
    ninja-build
    pkg-config
    curl
    qt6-base-dev
    libx11-dev
    libxtst-dev libxcomposite-dev
    libxfixes-dev
    ffmpeg
    pulseaudio-utils
    libzbar-dev
)

if command -v apt-get >/dev/null 2>&1; then
    MISSING=()
    for pkg in "${APT_PACKAGES[@]}"; do
        if ! dpkg -s "${pkg}" >/dev/null 2>&1; then
            MISSING+=("${pkg}")
        fi
    done
    if [[ ${#MISSING[@]} -gt 0 ]]; then
        echo "[PixPinX] 自动安装缺失系统组件: ${MISSING[*]}"
        sudo apt-get update -qq
        if ! sudo apt-get install -y "${MISSING[@]}"; then
            echo "[PixPinX] 尝试修复依赖状态并重试安装..."
            sudo apt-get --fix-broken install -y
            sudo apt-get install -y "${MISSING[@]}"
        fi
    else
        echo "[PixPinX] 所有系统组件均已就绪。"
    fi
else
    echo "[PixPinX] 提示: 未检测到 apt-get，请确保已安装 Qt6、X11、XTest、FFmpeg、PulseAudio(pactl) 和 ZBar。"
fi

mkdir -p "${ORT_DIR}" "${MODELS_DIR}" "${DESKTOP_DIR}" "${AUTOSTART_DIR}" "${PREFIX}/bin"

echo "[PixPinX] 2/5 检查 ONNX Runtime 与 PP-OCRv4 离线模型..."

# Idempotent download with exponential backoff + jitter
download_with_jitter() {
    local dst="$1"
    local url1="$2"
    local url2="${3:-}"
    if [[ -s "${dst}" ]]; then
        return 0
    fi
    local tmp="${dst}.tmp.$$"
    TMP_FILES+=("${tmp}")

    local urls=("${url1}")
    [[ -n "${url2}" ]] && urls+=("${url2}")

    for u in "${urls[@]}"; do
        local attempt=0
        while [[ ${attempt} -lt 3 ]]; do
            echo "[PixPinX] 下载 $(basename "${dst}") (尝试 $((attempt + 1))/3)..."
            if curl -fSL --connect-timeout 15 --max-time 180 "${u}" -o "${tmp}" && [[ -s "${tmp}" ]]; then
                mv -f "${tmp}" "${dst}"
                return 0
            fi
            rm -f "${tmp}"
            attempt=$((attempt + 1))
            if [[ ${attempt} -lt 3 ]]; then
                local jitter=$(( (RANDOM % 1000) ))
                local sleep_sec=$(( (1 << attempt) ))
                sleep "${sleep_sec}.${jitter}"
            fi
        done
        echo "[PixPinX] 源 ${u} 下载失败，尝试备用源..."
    done
    return 1
}

if [[ ! -e "${ORT_DIR}/lib/libonnxruntime.so" || ! -f "${ORT_DIR}/include/onnxruntime_cxx_api.h" ]]; then
    TMP_ORT="$(mktemp /tmp/ort_XXXXXX.tgz)"
    TMP_FILES+=("${TMP_ORT}")
    download_with_jitter \
        "${TMP_ORT}" \
        "https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VER}/onnxruntime-linux-x64-${ORT_VER}.tgz"
    tar -xzf "${TMP_ORT}" -C "${ORT_DIR}" --strip-components=1
    rm -f "${TMP_ORT}"
else
    echo "[PixPinX] ONNX Runtime v${ORT_VER} 已就绪。"
fi

download_with_jitter \
    "${MODELS_DIR}/ch_PP-OCRv4_det_infer.onnx" \
    "https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_det_infer.onnx" \
    "https://github.com/CVHub520/X-AnyLabeling/releases/download/v0.2.2/ch_PP-OCRv4_det_infer.onnx"

download_with_jitter \
    "${MODELS_DIR}/ch_PP-OCRv4_rec_infer.onnx" \
    "https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_rec_infer.onnx" \
    "https://github.com/CVHub520/X-AnyLabeling/releases/download/v0.2.2/ch_PP-OCRv4_rec_infer.onnx"

download_with_jitter \
    "${MODELS_DIR}/ppocr_keys_v1.txt" \
    "https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/main/ppocr/utils/ppocr_keys_v1.txt" \
    ""

echo "[PixPinX] 3/5 编译原生 C++20 二进制并运行单元测试..."
cmake -S "${APP_DIR}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
    -DONNXRUNTIME_ROOT="${ORT_DIR}"
cmake --build "${BUILD_DIR}" --parallel
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "[PixPinX] 4/5 停止旧实例并覆盖安装..."
if [[ -x "${BIN_PATH}" ]]; then
    "${BIN_PATH}" --quit >/dev/null 2>&1 || true
fi

# Escalating graceful stop -> SIGTERM -> SIGKILL so binary replacement never hits ETXTBSY
for _ in 1 2 3 4 5; do
    if ! pgrep -u "$(id -u)" -x pixpinx >/dev/null 2>&1; then
        break
    fi
    sleep 0.25
done
if pgrep -u "$(id -u)" -x pixpinx >/dev/null 2>&1; then
    pkill -u "$(id -u)" -TERM -x pixpinx >/dev/null 2>&1 || true
    sleep 0.4
fi
if pgrep -u "$(id -u)" -x pixpinx >/dev/null 2>&1; then
    pkill -u "$(id -u)" -KILL -x pixpinx >/dev/null 2>&1 || true
    sleep 0.2
fi

cmake --install "${BUILD_DIR}"

cat > "${DESKTOP_DIR}/pixpinx.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=PixPinX
GenericName=Screenshot, Pin, OCR & Screen Recorder
Comment=Native Linux X11 Screenshot, Pin-to-Screen, PP-OCRv4 Offline OCR & Screen Recorder
Exec=env QT_QPA_PLATFORM=xcb ${BIN_PATH}
Terminal=false
Categories=Utility;Graphics;AudioVideo;
StartupNotify=false
X-GNOME-Autostart-enabled=true
EOF
cp -f "${DESKTOP_DIR}/pixpinx.desktop" "${AUTOSTART_DIR}/pixpinx.desktop"

echo "[PixPinX] 5/5 自动重启 PixPinX 后台常驻实例..."
X11_DISPLAY="${DISPLAY:-:0}"
nohup setsid env QT_QPA_PLATFORM=xcb DISPLAY="${X11_DISPLAY}" "${BIN_PATH}" >/tmp/pixpinx.log 2>&1 </dev/null &
sleep 0.5

NEW_PID="$(pgrep -u "$(id -u)" -x pixpinx | head -n 1 || true)"
echo ""
if [[ -n "${NEW_PID}" ]]; then
    echo "[PixPinX] 安装完成并已自动重启！(PID: ${NEW_PID} · DISPLAY=${X11_DISPLAY})"
else
    echo "[PixPinX] 安装完成！未检测到活动 X11 图形会话，请在桌面环境下运行: pixpinx"
fi
echo "  日志位置: /tmp/pixpinx.log"
echo "  默认热键: Ctrl+1 截图 | Ctrl+2 贴图 | Ctrl+Shift+R 启停录屏 | Q 二维码识别"
