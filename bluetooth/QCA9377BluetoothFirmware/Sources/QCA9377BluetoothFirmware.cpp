//
//  QCA9377BluetoothFirmware.cpp
//

#include "QCA9377BluetoothFirmware.hpp"

#include <IOKit/IOLib.h>
#include <IOKit/usb/IOUSBHostDevice.h>

#define super IOService
OSDefineMetaClassAndStructors(QCA9377BluetoothFirmware, IOService)

#define BT_LOG(fmt, ...) IOLog("QCA9377-BT: " fmt "\n", ##__VA_ARGS__)

bool QCA9377BluetoothFirmware::init(OSDictionary *dictionary)
{
	if (!super::init(dictionary))
		return false;
	return true;
}

void QCA9377BluetoothFirmware::free()
{
	super::free();
}

IOService *QCA9377BluetoothFirmware::probe(IOService *provider, SInt32 *score)
{
	if (!super::probe(provider, score))
		return NULL;

	IOUSBHostDevice *device = OSDynamicCast(IOUSBHostDevice, provider);
	if (!device)
		return NULL;

	// Info.plist 已经按 idVendor / idProduct 过滤，这里只做兜底
	BT_LOG("probing %04x:%04x",
	       device->getDeviceDescriptor()->idVendor,
	       device->getDeviceDescriptor()->idProduct);

	if (score)
		*score = 10000;
	return this;
}

bool QCA9377BluetoothFirmware::start(IOService *provider)
{
	if (!super::start(provider))
		return false;

	IOUSBHostDevice *device = OSDynamicCast(IOUSBHostDevice, provider);
	if (!device) {
		BT_LOG("provider is not IOUSBHostDevice");
		return false;
	}

	if (!fUSB.open(device, this)) {
		BT_LOG("failed to open USB transport");
		return false;
	}

	if (!fQCA.attach(&fUSB)) {
		BT_LOG("failed to attach firmware loader");
		fUSB.close();
		return false;
	}

	bool ok = fQCA.upload();
	fUSB.close();

	if (!ok) {
		// 上传失败：不要占用设备，让 Apple 驱动按原样去试
		BT_LOG("firmware upload failed, giving up");
		return false;
	}

	// 固件就绪。把自己从设备上摘掉，让 IOBluetoothFamily 重新匹配。
	//
	// TODO: 如果摘掉之后 Apple 驱动没有自动绑定，改成在 fUSB.close()
	//       之前调用一次设备 reset 触发重新枚举，例如：
	//         device->reset();
	BT_LOG("firmware ready, handing off to IOBluetoothFamily");

	terminate(kIOServiceSynchronous);

	// 返回 false：本次 start 不成立，IOService 会继续为这个 nub 找别的驱动
	return false;
}

void QCA9377BluetoothFirmware::stop(IOService *provider)
{
	fUSB.close();
	super::stop(provider);
}
