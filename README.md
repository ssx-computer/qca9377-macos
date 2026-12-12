# QCA9377 macOS 驱动工程（Wi-Fi + 蓝牙）

目标机器：**Dell Inspiron 5570 (i3-6006U)** 上的高通组合卡。

| 功能 | 芯片 | 总线 | 设备 ID |
|---|---|---|---|
| Wi-Fi | QCA9377 (Dell DW1810) | PCIe | `168c:0042` |
| Bluetooth | QCA9377 蓝牙侧（Rome 3.2） | USB | `0cf3:e300` |

---

## ⚠️ 先读这段

这是**骨架，不是能用的驱动**。

- 代码没有编译过（开发环境是 Windows，无 Xcode）。
- 没有任何一次真机握手验证。
- 所有 `TODO` / `[VERIFY]` 标记都必须在 macOS + 真机上对着 Linux 源码补齐。

先读这两份清单，它们才是真正的工作量：

- `docs/PORTING-BTQCA.md` — 蓝牙要移植什么
- `docs/PORTING-ATH10K.md` — Wi-Fi 要移植什么

---

## 进度

| 模块 | 内容 | 状态 |
|---|---|---|
| 蓝牙 | kext 骨架 / USB 打开 / HCI 传输 | 代码已写，未编译 |
| 蓝牙 | btqca 固件上传流程 | 框架已写，opcode 待核对 |
| 蓝牙 | 让 Apple IOBluetoothFamily 接管 | 设计已定，待验证 |
| Wi-Fi | PCIe 枚举 / BAR0 映射 / MSI / 寄存器 dump | 代码已写，未编译 |
| Wi-Fi | BMI 固件下载 | 接口预留 |
| Wi-Fi | CE / HTC / WMI / 802.11 状态机 | 未开始 |
| Wi-Fi | IO80211Controller 接入 | 未开始 |
| 两者 | **AirDrop** | **不做，原理上做不到** |

### 关于 AirDrop

AirDrop 依赖 AWDL，而 AWDL 实现在 Apple 的 Broadcom Wi-Fi 驱动里，需要驱动 + 固件配合做时间片跳频、私有 Action 帧、身份握手。第三方驱动没有实现路径。**这张卡做不出 AirDrop，换 BCM94360NG 是唯一解法。**

---

## 目录结构

```
qca9377-macos/
├── bluetooth/QCA9377BluetoothFirmware/
│   ├── Info.plist                     # IOKit 匹配规则
│   └── Sources/
│       ├── QCA9377BluetoothFirmware.* # IOService 生命周期
│       ├── HCIUSB.*                   # USB 控制传输 / 事件接收
│       ├── QCABTFirmware.*            # btqca.c 的 macOS 移植
│       └── FirmwareBlobs.hpp          # 内嵌固件声明（由脚本生成）
├── wifi/QCA9377PCIe/
│   ├── Info.plist
│   └── Sources/
│       ├── QCA9377PCIe.*              # 第一阶段：PCIe + 寄存器
│       └── QCA9377Regs.hpp
├── docs/
├── scripts/
│   ├── fetch-firmware.sh              # 从 linux-firmware 下载
│   └── gen-firmware.sh                # xxd -> C 数组
├── Makefile
└── .github/workflows/build.yml
```

---

## 构建

需要 macOS + Xcode Command Line Tools。

目标系统：**macOS 12 (Monterey) 及以上**，同一个二进制在 12 / 13 / 14 / 15 上都能加载。

依据是实测的 Mach-O：用 `-kext -nostdlib` 链接出来的 kext **不含 `LC_VERSION_MIN_MACOSX`
或 `LC_BUILD_VERSION`**（只有 segments / symtab / UUID / source_version），内核不会用版本号
拒绝它；代码里也只用了 IOKit / IOUSBHost / IOPCIDevice 这些 10.11 之后没变过的 API，
`OSBundleLibraries` 只要求 `com.apple.kpi.* 8.0.0`。

```sh
bash scripts/fetch-firmware.sh firmware
bash scripts/gen-firmware.sh firmware
make            # 产物在 build/
```

没有 Mac 的话，把仓库推到 GitHub，Actions 会自动编译（见 `.github/workflows/build.yml`），
产物在 run 页面的 `kexts` artifact 里。

### 当前状态

CI 在 **macos-15 (arm64) 上用 `-arch x86_64` 交叉编译**，
两个 kext 都能编译成 `Mach-O 64-bit kext bundle x86_64`：

```
QCA9377BluetoothFirmware.kext   105 KB（含内嵌固件）
QCA9377PCIe.kext                 30 KB
```

> 能编译 ≠ 能加载，更 ≠ 能用。下一步是阶段 0/1 的真机验证。

### 系统版本

| 系统 | 驱动 | 那台 5570 |
|---|---|---|
| 12 Monterey | ✅ | 原生上限，最省事 |
| 13 Ventura | ✅ 驱动无差异 | 需要把 HD 520 伪装成 Kaby Lake（`device-id 0x5916`），否则没有核显加速 |
| 14 / 15 | ✅ 编译通过 | 同上，OpenCore 配置要求更严 |

支持性怎么验证的、装好之后怎么自检，写在 **[docs/MACOS13.md](docs/MACOS13.md)**。

唯一要注意的是将来接 `IO80211Controller`（Wi-Fi 阶段 4）：Ventura 起 IO80211Family 改动较大
（itlwm 也分成 Monterey / Ventura 两套分支），届时要么锁定一个系统版本，要么写两套。
蓝牙和 PCIe 阶段不受影响。

> 构建脚本是按标准 kext 编译参数写的，但**未经 macOS 实机验证**。第一次跑如果链接报错，先用 Xcode 的 "Kernel Extension" 模板生成一个空工程对比一下 flags。

---

## 测试顺序（重要）

不要一上来就插卡通电。按这个顺序走：

**阶段 0 — 环境**
1. Linux Live USB 上跑 `lspci -nn | grep -i 168c`、`lsusb | grep -i 0cf3`，确认两个 ID 和你机器对得上。
2. 在 Linux 下 `dmesg | grep -i -E 'ath10k|btqca'`，确认 Wi-Fi / 蓝牙在 Linux 里都能正常工作。**Linux 下都不能用的硬件，macOS 下更不可能。**

**阶段 1 — 蓝牙（先做这个）**
1. 只装蓝牙 kext，注入后看 `log show --last 1m | grep -i qca`。
2. 目标是日志里出现 `firmware upload done`，然后系统蓝牙图标亮起。

**阶段 2 — Wi-Fi 寄存器**
1. 装 Wi-Fi kext，只做 BAR0 dump。
2. 把 dump 出来的前 64 字节和 Linux 下 `lspci -xxx` 的前 64 字节对比，一致说明 PCIe 通路 OK。

**阶段 3 — 固件**
1. 实现 BMI，能读到 target info。
2. 能下载 `QCA9377/hw1.0/firmware-5.bin`。

**阶段 4 — 联网**
1. CE / HTC / WMI。
2. 最后才是 IO80211 接入。

---

## 法律与许可

- **QCA 固件**（rampatch / nvm / ath10k firmware）版权属于 Qualcomm，**不可再分发**。只允许在本地下载使用，所以 `firmware/` 和生成的 `FirmwareBlobs.cpp` 已在 `.gitignore` 里。
- **IO80211 私有头文件**：后续接 Wi-Fi 界面时要用 itlwm 项目逆向出来的头文件，那是 **GPL-2.0**。一旦引用，本工程整体必须按 GPL-2.0 发布。
- 自己用：ad-hoc 签名 + OpenCore 注入即可，SIP 可保持开启。
- 分发：需要 Developer ID + 公证，且 kext 在 Apple Silicon 上无法加载。
