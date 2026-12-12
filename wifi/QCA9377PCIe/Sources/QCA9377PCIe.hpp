//
//  QCA9377PCIe.hpp
//
//  第一阶段：只验证 PCIe 通路。
//    - 打开 PCI 设备、映射 BAR0
//    - 建立寄存器读写
//    - dump 一段寄存器，和 Linux 下对比
//    - 开 MSI / 中断（为后面 CE 做准备）
//
//  这一版故意不碰 IO80211，也不碰固件下载。
//  先证明"能碰到芯片"，再往上长。
//

#ifndef QCA9377_PCIE_HPP
#define QCA9377_PCIE_HPP

#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOInterruptEventSource.h>

class QCA9377PCIe : public IOService {
	OSDeclareDefaultStructors(QCA9377PCIe)

public:
	virtual bool      init(OSDictionary *dictionary = 0) APPLE_KEXT_OVERRIDE;
	virtual void      free() APPLE_KEXT_OVERRIDE;
	virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
	virtual bool      start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void      stop(IOService *provider) APPLE_KEXT_OVERRIDE;

private:
	UInt32 read32(UInt32 offset);
	void   write32(UInt32 offset, UInt32 value);

	bool mapBAR();
	bool setUpInterrupts();
	void dumpZeroPage();
	bool probeBootloader();

	void handleInterrupt(IOInterruptEventSource *source, int count);

	IOPCIDevice           *fPCIDevice;
	IOMemoryMap           *fBAR0;
	volatile UInt32       *fRegs;
	IOWorkLoop            *fWorkLoop;
	IOInterruptEventSource *fIntSource;
};

#endif
