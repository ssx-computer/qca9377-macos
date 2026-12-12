#!/usr/bin/env bash
# 把二进制固件转成 C 数组，编进 kext（kext 不能读文件）。
set -euo pipefail

SRC="${1:-firmware}"
OUT="${2:-bluetooth/QCA9377BluetoothFirmware/Sources/FirmwareBlobs.cpp}"

mkdir -p "$(dirname "$OUT")"

: > "$OUT"
{
    echo "// 自动生成，勿手改。源: scripts/gen-firmware.sh"
    echo "#include \"FirmwareBlobs.hpp\""
    echo
} >> "$OUT"

gen() {
    local src="$1" name="$2"
    if [ ! -s "$src" ]; then
        echo "[warn] 缺少 ${src}，跳过"
        return
    fi
    echo "[gen ] $name <- $src"
    # xxd -i 产生 unsigned char NAME[] 和 unsigned int NAME_len
    xxd -i -n "$name" "$src" >> "$OUT"
    echo >> "$OUT"
}

gen "$SRC/qca/rampatch_usb_00000302.bin" "qca_rampatch_usb_00000302"
gen "$SRC/qca/nvm_usb_00000302.bin"      "qca_nvm_usb_00000302"

echo "写入 $OUT"
