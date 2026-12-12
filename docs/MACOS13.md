# macOS 13 (Ventura) 支持说明

结论：**支持**。目标是 macOS 13.0+，同一个 kext 二进制在 12 / 13 / 14 / 15 上都能加载。
这份文档记录"支持"是怎么验证的，以及在真机上怎么自检。

---

## 1. 为什么能加载：产物没有版本门槛

kext 用 `-kext -nostdlib` 链接，`otool -l` 里只有：

```
LC_SEGMENT_64 ×3  LC_SYMTAB  LC_DYSYMTAB  LC_UUID  LC_SOURCE_VERSION
```

**没有 `LC_VERSION_MIN_MACOSX`，也没有 `LC_BUILD_VERSION`。** 内核在加载 kext 时不会拿
版本号做比较——它只看两件事：`OSBundleLibraries` 声明的依赖是否满足，以及未定义符号
能不能在已加载的内核里解析到。

- `OSBundleLibraries` 只要 `com.apple.kpi.{bsd,iokit,libkern,mach,unsupported} 8.0.0`
  和 `com.apple.iokit.IOUSBHostFamily 1.0.0`，这些都是十年没升过的下限，13 上必然满足。
- `-mmacosx-version-min=13.0` 不是加载门槛，它是**编译期可用性检查**：配合
  `-Werror=unguarded-availability`，只要代码里用了比 13.0 新的 API，CI 直接编译失败。

## 2. 用到的 API 全部早于 13

| 头文件 | 用到的接口 | 引入版本 |
|---|---|---|
| `IOKit/IOService.h` | `start/probe/stop/free`, `terminate` | 10.0 |
| `IOKit/IOPCIDevice.h` | `mapDeviceMemoryWithIndex`, `configRead32` | 10.0 |
| `IOKit/IOMemoryDescriptor.h` | `withAddressRange` | 10.0 |
| `IOKit/usb/IOUSBHostDevice.h` | `open`, `deviceRequest`(同步重载) | 10.11 |
| `IOKit/usb/IOUSBHostInterface.h` | `copyPipe`, `getInterfaceDescriptor` | 10.11 |
| `IOKit/usb/IOUSBHostPipe.h` | `io(desc, len, &actual, timeout)` | 10.11 |
| `IOKit/usb/StandardUSB.h` | `DeviceRequest`, `getNextAssociatedDescriptorWithType` | 10.11 |

`IOUSBHostFamily` 这条线（也就是蓝牙 kext 的全部依赖）从 10.11 到 15 签名没变过，
所以 13 上不需要任何 `#if __MAC_OS_X_VERSION_MAX_ALLOWED` 分支。

`nm -u` 的完整未定义符号列表在每次 CI 的 **Undefined symbols** 步骤里，可以自行核对。

## 3. 13 上唯一会分叉的地方（还没写）

现在两个 kext 都不碰 `IO80211Family`。等 Wi-Fi 做到接 `IO80211Controller`（阶段 4）时，
Ventura 的 IO80211 和 Monterey 差异很大（itlwm 因此维护两套分支），那时才会出现
`#if defined(MAC_OS_VERSION_13_0)` 之类的代码。蓝牙和 PCIe 阶段不受影响。

---

## 4. 装到 13 上之后的 60 秒自检

```sh
# 1. 系统版本，确认真的是 13
sw_vers

# 2. kext 是否被加载（两个都应该出现）
kmutil showloaded --list-only | grep -i qca9377

# 3. 匹配到了哪个设备（应该看到 IOPCIDevice 168c,42 / IOUSBHostDevice 0cf3,e300）
ioreg -rc QCA9377PCIe -l | head -40
ioreg -rc QCA9377BluetoothFirmware -l | head -40

# 4. 内核日志：PCIe 阶段应该打出 BAR0 地址和寄存器 dump
log show --last 3m --predicate 'eventMessage CONTAINS "QCA9377"' --info --debug

# 5. 蓝牙有没有走到固件上传
log show --last 3m --predicate 'eventMessage CONTAINS "QCA9377-BT"' --info --debug
```

**预期结果**：

- 步骤 2、3：两个 kext 都出现 → 匹配和加载没问题，13 兼容性这一关过了。
- 步骤 4：有 BAR0 / 寄存器输出 → PCIe 通路成立。
- 步骤 5：暂时不该出现 `firmware upload complete`，因为固件上传流程还没在真机上调过。

如果步骤 2 里没有 kext，先看：

```sh
kmutil showloaded --list-only | grep -iE "IOUSBHost|IOBluetoothHostControllerUSBTransport"
log show --last 5m --predicate 'eventMessage CONTAINS "kmutil" OR eventMessage CONTAINS "kext"' | tail -50
```

常见原因：OpenCore `Kernel → Add` 里没勾 `Enabled`，或者 `Arch` 不是 `x86_64`。

## 5. 跟驱动无关、但会挡你的两件事

1. **HD 520 核显**：Ventura 删了 Skylake 驱动。要图形加速得把 iGPU 的 `device-id`
   伪装成 Kaby Lake（`0x5916`）+ 对应 framebuffer；否则系统能跑但很卡。
2. **`/Library/Extensions` 安装方式**：13 上要手动批准。走 OpenCore 启动注入不需要，
   这也是推荐路径。

## 6. 仍然不支持的

- **AirDrop / AWDL**：原理性缺失，见 README。
- **Wi-Fi 上网**：阶段 2 起（BMI 固件下载）还没写。
