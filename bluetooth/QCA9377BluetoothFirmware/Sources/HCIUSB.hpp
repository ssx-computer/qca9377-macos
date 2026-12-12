//
//  HCIUSB.hpp
//  QCA9377BluetoothFirmware
//
//  USB 传输层：对应 Linux 的 drivers/bluetooth/btusb.c
//  只实现"发一条 HCI 命令 / 读一条 HCI 事件"的同步语义，
//  够跑固件上传。真正跑起来要换成常驻接收线程 + 队列。
//

#ifndef QCA9377_HCIUSB_HPP
#define QCA9377_HCIUSB_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <kern/sync_sema.h>

class HCIUSB {
public:
	HCIUSB();
	~HCIUSB();

	bool open(IOUSBHostDevice *device, IOService *owner);
	void close();

	/// 发一个 HCI 命令包（opcode + plen + params，不含 0x01 类型字节）。
	IOReturn sendCommand(const void *packet, uint32_t length);

	/// 从 interrupt IN 端点读一个事件包（含 0x04 类型字节）。
	IOReturn readEvent(void *buffer, uint32_t capacity, uint32_t *transferred);

private:
	static void controlComplete(void *owner, void *parameter,
	                            IOReturn status, uint32_t actual);
	static void pipeComplete(void *owner, void *parameter,
	                         IOReturn status, uint32_t actual);

	IOUSBHostPipe *findEventPipe();
	IOReturn waitCompletion(uint32_t timeoutMs);

	IOUSBHostDevice    *fDevice;
	IOUSBHostInterface *fInterface;
	IOUSBHostPipe      *fEventPipe;

	IOLock        *fLock;
	semaphore_t    fSema;
	IOReturn       fStatus;
	uint32_t       fTransferred;
	bool           fOpened;
};

#endif /* QCA9377_HCIUSB_HPP */
