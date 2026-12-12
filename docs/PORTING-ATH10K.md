# Wi-Fi 移植清单：ath10k → macOS kext

Linux 参考源码目录：`drivers/net/wireless/ath/ath10k/`

本工程只做到 **阶段 2（PCIe + 寄存器 dump）**，后面的是路线图。

## 阶段 1：PCIe 通路（本次交付）

| Linux | 作用 | macOS 落点 |
|---|---|---|
| `ath10k_pci_probe` | 打开 PCI 设备、映射 BAR0 | `QCA9377PCIe::start` |
| `ath10k_pci_enable_msi` | 开 MSI | `QCA9377PCIe::enableInterrupts` |
| `ath10k_pci_read32 / write32` | 寄存器访问 | `QCA9377PCIe::read32 / write32` |

**验收**：dump 出 BAR0 前 64 字节，和 Linux 下 `lspci -xxx -s xx:xx.0` 对齐。

注意：QCA6174 家族的寄存器访问要带 `SOC_CORE_BASE_ADDRESS` 偏移（0x00820000），
不是直接读写 BAR0 绝对偏移。`QCA9377Regs.hpp` 里已标注。

## 阶段 2：BMI 固件下载

| Linux | 作用 |
|---|---|
| `ath10k_bmi_get_target_info` | 读芯片启动状态 |
| `ath10k_bmi_write_memory` | 写固件到目标内存 |
| `ath10k_bmi_execute` | 跳到固件入口 |
| `ath10k_bmi_done` | 结束 bootloader |

文件：`ath10k/QCA9377/hw1.0/firmware-5.bin`

**验收**：能读到 target info（chip_id 应为 0x0000000d 一类），固件加载后芯片不再回 bootloader。

## 阶段 3：CE / HIF

| Linux | 作用 |
|---|---|
| `pci.c` 的 `ath10k_pci_ce_init` | Copy Engine 环形队列 |
| `hif.c` | host 与 target 的消息通道 |
| `htc/` | HTC 层，服务 ID 协商 |

这是整个移植里最重的一块：多组 CE 管道、MSI 中断分发、异步消息。

## 阶段 4：WMI

| Linux | 作用 |
|---|---|
| `wmi.c` / `wmi-tlv.c` | 扫描、连接、密钥管理 |
| `mac.c` | 802.11 状态机 |
| `htt/` | 数据路径 |

## 阶段 5：IO80211 接入（最后）

- 写 `IO80211Controller` / `IO80211Interface` 子类。
- 需要 itlwm 逆向出来的 `include/IO80211/*.h`（**GPL-2.0**）。
- `IO80211Family` 每个 macOS 大版本都会变，要按 Monterey / Ventura 分别适配。

**到这一步之前，不要碰 IO80211**，否则你会在一个看不见的抽象层上调试硬件。

## 现实评估

`itlwm` 面对的是 Intel 固件，尚且有完整开源固件 ABI。高通这边只能对着 ath10k 逐段翻译，
且 **1×1 卡上限 433 Mbps**。这是个月级别的项目，不是周。
