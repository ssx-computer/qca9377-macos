#!/usr/bin/env bash
# 从 linux-firmware 拉取 QCA9377 需要的固件到本地目录。
# 固件版权属于 Qualcomm，仅本地使用，不要提交到仓库。
set -euo pipefail

DEST="${1:-firmware}"
BASE="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain"

mkdir -p "$DEST/qca" "$DEST/ath10k/QCA9377/hw1.0"

fetch() {
    local rel="$1"
    local out="$DEST/$rel"
    if [ -s "$out" ]; then
        echo "[skip] $rel"
        return
    fi
    echo "[get ] $rel"
    curl -fL --retry 3 -o "$out" "$BASE/$rel"
}

# --- 蓝牙 (Rome 3.2) ---
fetch "qca/rampatch_usb_00000302.bin"
fetch "qca/nvm_usb_00000302.bin"

# --- Wi-Fi (ath10k) ---
fetch "ath10k/QCA9377/hw1.0/firmware-5.bin"
fetch "ath10k/QCA9377/hw1.0/board-2.bin"

echo
echo "完成，文件在 $DEST："
find "$DEST" -type f -printf '  %-60p %8s bytes\n' 2>/dev/null || find "$DEST" -type f -exec ls -l {} \;
