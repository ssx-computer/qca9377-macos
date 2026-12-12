//
//  QCABTFirmware.hpp
//  对应 Linux drivers/bluetooth/btqca.c
//
//  流程：读 ROM 版本 -> 判定 SoC -> 传 patch config -> 传 rampatch
//        -> 传 nvm config -> 传 nvm -> HCI Reset
//

#ifndef QCA9377_QCABTFIRMWARE_HPP
#define QCA9377_QCABTFIRMWARE_HPP

#include <IOKit/IOTypes.h>
#include "HCIUSB.hpp"

class QCABTFirmware {
public:
	struct Version {
		uint8_t  hciVersion;
		uint16_t hciRevision;
		uint8_t  lmpVersion;
		uint16_t manufacturer;
		uint16_t lmpSubversion;
	};

	enum SocType {
		kSocUnknown = 0,
		kSocRome32,		// QCA9377
	};

	QCABTFirmware();
	~QCABTFirmware();

	bool attach(HCIUSB *usb);

	/// 整个上传流程。成功后芯片应变成可用的标准 HCI 控制器。
	bool upload();

	SocType socType() const { return fSoc; }

private:
	bool sendHCI(uint16_t opcode, const void *params, uint8_t plen,
	             uint8_t *outStatus, uint16_t *outLen);

	bool readLocalVersion(Version *v);
	bool selectSoC(const Version &v);

	bool sendPatchConfig();
	bool sendNVMConfig();
	bool downloadBlob(const char *name, const unsigned char *data, uint32_t len);

	HCIUSB *fUSB;
	SocType fSoc;
};

#endif
