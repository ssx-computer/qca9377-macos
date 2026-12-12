//
//  QCA9377PCIe.cpp
//
//  第一阶段目标：证明 macOS 能正常访问这颗芯片的 PCIe 配置空间和 BAR0。
//  跑通标准：日志里的 BAR0 dump 和 Linux 下 `lspci -xxx` 的前 64 字节对得上。
//

#include "QCA9377PCIe.hpp"
#include "QCA9377Regs.hpp"

#include <IOKit/IOLib.h>
#include <libkern/OSByteOrder.h>

#define super IOService
OSDefineMetaClassAndStructors(QCA9377PCIe, IOService)

#define WIFI_LOG(fmt, ...) IOLog("QCA9377-WiFi: " fmt "\n", ##__VA_ARGS__)

bool QCA9377PCIe::init(OSDictionary *dictionary)
{
	if (!super::init(dictionary))
		return false;
	fPCIDevice = NULL;
	fBAR0 = NULL;
	fRegs = NULL;
	fWorkLoop = NULL;
	fIntSource = NULL;
	return true;
}

void QCA9377PCIe::free()
{
	super::free();
}

IOService *QCA9377PCIe::probe(IOService *provider, SInt32 *score)
{
	if (!super::probe(provider, score))
		return NULL;

	IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
	if (!pci)
		return NULL;

	UInt16 vendor = pci->configRead16(kIOPCIConfigVendorID);
	UInt16 device = pci->configRead16(kIOPCIConfigDeviceID);
	WIFI_LOG("probe %04x:%04x", vendor, device);

	if (score)
		*score = 1000;
	return this;
}

bool QCA9377PCIe::start(IOService *provider)
{
	if (!super::start(provider))
		return false;

	fPCIDevice = OSDynamicCast(IOPCIDevice, provider);
	if (!fPCIDevice) {
		WIFI_LOG("provider is not IOPCIDevice");
		return false;
	}

	if (fPCIDevice->open(this) != kIOReturnSuccess) {
		WIFI_LOG("open PCI device failed");
		return false;
	}

	fPCIDevice->setBusMasterEnable(true);
	fPCIDevice->setMemoryEnable(true);

	// 让设备留在 D0，否则寄存器可能读回 0xffffffff。
	// 严格做法是实现 setPowerState + registerPowerDriver，这里先简单处理。
	fPCIDevice->enablePCIPowerManagement(kPCIPMCSPowerStateD0);

	if (!mapBAR())
		goto fail;

	dumpZeroPage();

	if (!probeBootloader())
		WIFI_LOG("bootloader probe failed (阶段 1 阶段可忽略)");

	if (!setUpInterrupts())
		WIFI_LOG("interrupt setup failed (dump 仍有效)");

	WIFI_LOG("stage 1 attached");
	return true;

fail:
	if (fBAR0) {
		fBAR0->release();
		fBAR0 = NULL;
	}
	fPCIDevice->close(this);
	fPCIDevice = NULL;
	return false;
}

void QCA9377PCIe::stop(IOService *provider)
{
	if (fIntSource) {
		fIntSource->disable();
		if (fWorkLoop)
			fWorkLoop->removeEventSource(fIntSource);
		fIntSource->release();
		fIntSource = NULL;
	}
	if (fWorkLoop) {
		fWorkLoop->release();
		fWorkLoop = NULL;
	}
	if (fBAR0) {
		fBAR0->release();
		fBAR0 = NULL;
		fRegs = NULL;
	}
	if (fPCIDevice) {
		fPCIDevice->close(this);
		fPCIDevice = NULL;
	}
	super::stop(provider);
}

bool QCA9377PCIe::mapBAR()
{
	fBAR0 = fPCIDevice->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0,
	                                                kIOMapAnywhere);
	if (!fBAR0) {
		WIFI_LOG("map BAR0 failed");
		return false;
	}

	fRegs = (volatile UInt32 *)fBAR0->getVirtualAddress();
	WIFI_LOG("BAR0 mapped, length = 0x%llx", fBAR0->getLength());
	return true;
}

UInt32 QCA9377PCIe::read32(UInt32 offset)
{
	// ath10k 访问的是 SOC_CORE_BASE_ADDRESS | reg，不是 BAR0 绝对偏移
	return OSReadLittleInt32((volatile void *)fRegs, kQCA9377SoCCoreBase + offset);
}

void QCA9377PCIe::write32(UInt32 offset, UInt32 value)
{
	OSWriteLittleInt32((volatile void *)fRegs, kQCA9377SoCCoreBase + offset, value);
}

void QCA9377PCIe::dumpZeroPage()
{
	WIFI_LOG("BAR0 前 0x%x 字节（和 Linux 下 lspci -xxx 对比）:", kDumpLength);
	for (UInt32 off = 0; off < kDumpLength; off += 16) {
		UInt32 a = OSReadLittleInt32((volatile void *)fRegs, off + 0);
		UInt32 b = OSReadLittleInt32((volatile void *)fRegs, off + 4);
		UInt32 c = OSReadLittleInt32((volatile void *)fRegs, off + 8);
		UInt32 d = OSReadLittleInt32((volatile void *)fRegs, off + 12);
		IOLog("QCA9377-WiFi:   %04x: %08x %08x %08x %08x\n", off, a, b, c, d);
	}
}

bool QCA9377PCIe::probeBootloader()
{
	// TODO: 对照 ath10k_bmi_get_target_info()
	//   1. 往 BMI 窗口写 "get target info" 命令
	//   2. 读回 chip_id / version
	//   3. 判断当前在 bootloader 还是已经 boot
	//
	// 这里只读一个 SOC ID 做连通性检查。
	UInt32 socId = read32(kRegSOCID);
	WIFI_LOG("SOC ID @0x%x = 0x%08x", kRegSOCID, socId);

	if (socId == 0xFFFFFFFF || socId == 0x00000000) {
		WIFI_LOG("SOC ID 看起来无效，检查 power / BAR 映射");
		return false;
	}
	return true;
}

bool QCA9377PCIe::setUpInterrupts()
{
	fWorkLoop = IOWorkLoop::workLoop();
	if (!fWorkLoop) {
		WIFI_LOG("IOWorkLoop::workLoop failed");
		return false;
	}

	// TODO: 强制 MSI，legacy INTA 在 QCA6174 上不可靠：
	//   fPCIDevice->configureInterrupts(kIOInterruptTypePCIMessaged, 1, 0, 0);
	fIntSource = IOInterruptEventSource::interruptEventSource(
		this,
		OSMemberFunctionCast(IOInterruptEventSource::Action, this,
		                     &QCA9377PCIe::handleInterrupt),
		fPCIDevice, 0);
	if (!fIntSource) {
		WIFI_LOG("interruptEventSource failed");
		return false;
	}

	if (fWorkLoop->addEventSource(fIntSource) != kIOReturnSuccess) {
		WIFI_LOG("addEventSource failed");
		fIntSource->release();
		fIntSource = NULL;
		return false;
	}

	fIntSource->enable();
	WIFI_LOG("interrupt source enabled");
	return true;
}

void QCA9377PCIe::handleInterrupt(IOInterruptEventSource *source, int count)
{
	// TODO: 读中断状态寄存器并清位，再分发给 CE。现在只是观测量。
	static UInt32 seen = 0;
	if (seen < 8) {
		WIFI_LOG("interrupt fired (count=%d)", count);
		seen++;
	}
}
