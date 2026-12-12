//
//  QCA9377BluetoothFirmware.hpp
//
//  IOService 生命周期。
//
//  设计要点：
//    Apple 的 IOBluetoothHostControllerUSBTransport 也匹配同一个 USB 设备。
//    我们用更高的 IOProbeScore 先赢，上传完固件后 terminate() 自己，
//    让 IOService 重新 probe，Apple 驱动接管已经"活过来"的 HCI 控制器。
//

#ifndef QCA9377_BLUETOOTH_FIRMWARE_HPP
#define QCA9377_BLUETOOTH_FIRMWARE_HPP

#include <IOKit/IOService.h>
#include "HCIUSB.hpp"
#include "QCABTFirmware.hpp"

class QCA9377BluetoothFirmware : public IOService {
	OSDeclareDefaultStructors(QCA9377BluetoothFirmware)

public:
	virtual bool      init(OSDictionary *dictionary = 0) APPLE_KEXT_OVERRIDE;
	virtual void      free() APPLE_KEXT_OVERRIDE;
	virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
	virtual bool      start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void      stop(IOService *provider) APPLE_KEXT_OVERRIDE;

private:
	HCIUSB        fUSB;
	QCABTFirmware fQCA;
};

#endif
