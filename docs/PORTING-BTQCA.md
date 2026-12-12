# 蓝牙移植清单：btusb / btqca.c → macOS kext

Linux 参考源码：

```
drivers/bluetooth/btusb.c     # USB 传输层
drivers/bluetooth/btqca.c     # 高通固件上传
drivers/bluetooth/btqca.h
```

## 1. 设备与固件对应

| 项 | 值 |
|---|---|
| USB VID | `0x0CF3` (Qualcomm Atheros) |
| USB PID | `0xE300`（以 `lsusb` 实测为准） |
| SoC | Rome 3.2 |
| rampatch | `qca/rampatch_usb_00000302.bin` |
| nvm | `qca/nvm_usb_00000302.bin` |

> 如果实测 PID 不是 `0xE300`，改 `Info.plist` 里的 `idProduct` 即可。
> 先用 `lsusb -v` 看 `bDeviceClass`，应为 `0xE0 / 0x01 / 0x01`（Wireless / RF / Bluetooth）。

## 2. 要移植的函数

按这个顺序一个个搬：

| Linux 函数 | 文件 | macOS 落点 | 说明 |
|---|---|---|---|
| `btusb_probe` (HCI 部分) | btusb.c | `HCIUSB::open` | 打开接口、拿 interrupt IN 管道 |
| `btusb_send_frame` | btusb.c | `HCIUSB::sendCommand` | 控制传输到 EP0 |
| `btusb_recv_intr` | btusb.c | `HCIUSB::readEvent` | 中断端点读事件，需要环形缓冲 |
| `qca_read_soc_version` | btqca.c | `QCABTFirmware::readLocalVersion` | HCI Read Local Version (0x1001) |
| `qca_send_patch_config_cmd` | btqca.c | `QCABTFirmware::sendPatchConfig` | 传 ROM/patch 版本给芯片 |
| `qca_download_firmware` | btqca.c | `QCABTFirmware::downloadImage` | 分段上传 |
| `qca_setup` | btqca.c | `QCABTFirmware::upload` 尾部 | 收尾 + reset |

## 3. 必须核对的常量

`QCABTFirmware.cpp` 里标了 `[VERIFY]` 的都是从 `btqca.h` 抄，不要猜：

- `EDL_PATCH_CMD_OP` — patch 下载用的厂商 opcode
- `EDL_PATCH_CMD_LEN` — 单次最大长度
- `struct qca_btsoc_version` 的布局
- `QCA_ROM_VERSION_...` / `soc_type` 判定表

## 4. macOS 特有的坑

### 4.1 固件不能读文件
kext 跑在内核里，**不能直接 open 普通文件**。两个办法：

- **内嵌**（本工程采用）：构建时用 `xxd -i` 把 .bin 转成 C 数组打进二进制。
- 用户态 helper 在加载前把固件塞进 IOMemoryDescriptor——复杂度高，不推荐。

### 4.2 抢在 Apple 驱动之前
Apple 的 `IOBluetoothHostControllerUSBTransport` 也会匹配同一个 USB 设备。
本工程用两条手段：

1. `IOProbeScore = 10000`，比默认高，先赢匹配。
2. 上传完固件后 `terminate()` 自己，让 IOService 重新 probed，Apple 驱动接管已经"活过来"的 HCI 设备。

> 如果 terminate 后 Apple 驱动没自动接上，改成上传完成后主动 reset 设备触发重新枚举。

### 4.3 Monterey 以后还要 BlueToolFixup
Apple 在新系统里对非 Broadcom 控制器有厂商校验，`BlueToolFixup.kext` 就是绕这个的，
它和本 kext 不冲突，一起注入。

### 4.4 事件接收
`readEvent` 现在只是"发一条命令、读一条事件"，只够跑固件上传。
真正跑起来后需要改成常驻的接收线程 + 队列，否则 HCI 事件会丢。

## 5. 完成标准

- [ ] `log show` 出现 `QCA9377: ROM version = 0x....`
- [ ] 出现 `QCA9377: rampatch uploaded (N bytes)`
- [ ] 出现 `QCA9377: nvm uploaded (N bytes)`
- [ ] 系统蓝牙开关可点、能看到设备名
- [ ] 能连一个蓝牙鼠标或耳机
