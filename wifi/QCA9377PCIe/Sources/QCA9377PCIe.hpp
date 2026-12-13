// SPDX-License-Identifier: ISC
/*
 * QCA9377 PCIe driver.
 * Stage 1: PCI config/BAR0 access.
 * Stage 2: cold/warm reset, diagnostic CE, BMI and firmware upload.
 * HTC/WMI and IO80211 are intentionally not started yet.
 */

#ifndef QCA9377_PCIE_HPP
#define QCA9377_PCIE_HPP

#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include "QCABMI.hpp"
#include "QCAFirmware.hpp"

class QCA9377PCIe : public IOService {
	OSDeclareDefaultStructors(QCA9377PCIe)

public:
	virtual bool      init(OSDictionary *dictionary = 0) APPLE_KEXT_OVERRIDE;
	virtual void      free() APPLE_KEXT_OVERRIDE;
	virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
	virtual bool      start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void      stop(IOService *provider) APPLE_KEXT_OVERRIDE;

private:
	UInt32 read32(UInt32 address);
	void   write32(UInt32 address, UInt32 value);

	bool mapBAR();
	void dumpPCIConfig();
	bool probeBootloader();
	bool firmwareUploadEnabled();
	bool bootFirmware();

	IOReturn getBoardIDFromOTP(const QCA9377FirmwareImage& firmware,
	                           bool *valid, UInt32 *boardID, UInt32 *chipID);
	IOReturn selectBoardData(const QCA9377FirmwareImage& firmware,
	                         bool idsValid, UInt32 boardID, UInt32 chipID,
	                         const UInt8 **data, UInt32 *length);
	IOReturn downloadBoardData(const UInt8 *data, UInt32 length);
	IOReturn downloadAndRunOTP(const QCA9377FirmwareImage& firmware);

	IOPCIDevice     *fPCIDevice;
	IOMemoryMap     *fBAR0;
	volatile UInt32 *fRegs;
	QCACopyEngine    fCE;
	QCABMI           fBMI;
	bool             fFirmwareUploaded;
};

#endif
