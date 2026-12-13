#!/usr/bin/env bash
# 把二进制固件转成 C 数组，编进 kext（kext 不能读文件）。
set -euo pipefail

SRC="${1:-firmware}"
BT_OUT="${2:-bluetooth/QCA9377BluetoothFirmware/Sources/FirmwareBlobs.cpp}"
WF_OUT="${3:-wifi/QCA9377PCIe/Sources/WiFiFirmwareBlobs.cpp}"

mkdir -p "$(dirname "$BT_OUT")" "$(dirname "$WF_OUT")"

write_header() {
    local out="$1" header="$2"
    : > "$out"
    {
        echo "// 自动生成，勿手改。源: scripts/gen-firmware.sh"
        echo "#include \"${header}\""
        echo
    } >> "$out"
}

gen() {
    local out="$1" src="$2" name="$3"
    if [ ! -s "$src" ]; then
        echo "[error] 缺少 ${src}" >&2
        return 1
    fi
    echo "[gen ] $name <- $src"
    # xxd -i 产生 unsigned char NAME[] 和 unsigned int NAME_len
    xxd -i -n "$name" "$src" >> "$out"
    echo >> "$out"
}

write_header "$BT_OUT" "FirmwareBlobs.hpp"
gen "$BT_OUT" "$SRC/qca/rampatch_usb_00000302.bin" "qca_rampatch_usb_00000302"
gen "$BT_OUT" "$SRC/qca/nvm_usb_00000302.bin"      "qca_nvm_usb_00000302"

write_header "$WF_OUT" "WiFiFirmwareBlobs.hpp"
gen "$WF_OUT" "$SRC/ath10k/QCA9377/hw1.0/firmware-5.bin" "qca9377_firmware_5"
gen "$WF_OUT" "$SRC/ath10k/QCA9377/hw1.0/board-2.bin"    "qca9377_board_2"

echo "写入 $BT_OUT"
echo "写入 $WF_OUT"
