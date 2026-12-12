//
//  HCIUSB.hpp
//  QCA9377BluetoothFirmware
//
//  USB 传输层：对应 Linux 的 drivers/bluetooth/btusb.c
//  用 IOUSBHost 的同步接口：deviceRequest(...) / io(...)
//

#ifndef QCA9377_HCIUSB_HPP
#define QCA9377_HCIUSB_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <IOKit/usb/StandardUSB.h>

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
	IOUSBHostInterface *findInterface();
	IOUSBHostPipe      *findEventPipe();

	IOUSBHostDevice    *fDevice;
	IOUSBHostInterface *fInterface;
	IOUSBHostPipe      *fEventPipe;
	IOService          *fOwner;
	bool                fOpened;
};

#endif /* QCA9377_HCIUSB_HPP */
