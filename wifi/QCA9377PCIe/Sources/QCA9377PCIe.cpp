// SPDX-License-Identifier: ISC
#include "QCA9377PCIe.hpp"
#include "QCA9377Regs.hpp"
#include "WiFiFirmwareBlobs.hpp"

#include <IOKit/IOLib.h>
#include <libkern/OSByteOrder.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/libkern.h>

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
	fFirmwareUploaded = false;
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
	fPCIDevice->enablePCIPowerManagement(kPCIPMCSPowerStateD0);

	bool registersOK = false;
	if (!mapBAR())
		goto fail;

	dumpPCIConfig();
	registersOK = probeBootloader();

	if (registersOK && firmwareUploadEnabled()) {
		if (!bootFirmware())
			WIFI_LOG("stage 2 failed; remaining attached for register diagnostics");
	} else {
		WIFI_LOG("firmware upload disabled or registers invalid; stage 1 only");
	}

	// BMI is polling-only. Do not enable legacy INTx here: an unacked interrupt
	// during reset can stall the machine. MSI/CE interrupt service belongs to HTC.
	WIFI_LOG("attached (firmwareUploaded=%d)", fFirmwareUploaded);
	return true;

fail:
	fCE.shutdown();
	if (fBAR0) {
		fBAR0->release();
		fBAR0 = NULL;
		fRegs = NULL;
	}
	fPCIDevice->close(this);
	fPCIDevice = NULL;
	return false;
}

void QCA9377PCIe::stop(IOService *provider)
{
	fCE.shutdown();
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
	if (!fRegs)
		return false;
	WIFI_LOG("BAR0 mapped, length = 0x%llx", fBAR0->getLength());
	return true;
}

UInt32 QCA9377PCIe::read32(UInt32 address)
{
	if (!fRegs || address + sizeof(UInt32) > fBAR0->getLength())
		return 0xffffffff;
	return OSReadLittleInt32((volatile void *)fRegs, address);
}

void QCA9377PCIe::write32(UInt32 address, UInt32 value)
{
	if (!fRegs || address + sizeof(UInt32) > fBAR0->getLength())
		return;
	OSWriteLittleInt32((volatile void *)fRegs, address, value);
}

void QCA9377PCIe::dumpPCIConfig()
{
	// PCI configuration space is what Linux lspci -xxx prints. BAR0 is a
	// different address space and must not be compared with that output.
	WIFI_LOG("PCI configuration space, first 64 bytes:");
	for (UInt32 offset = 0; offset < 0x40; offset += 16) {
		WIFI_LOG("  %04x: %08x %08x %08x %08x", offset,
		         fPCIDevice->configRead32(offset + 0),
		         fPCIDevice->configRead32(offset + 4),
		         fPCIDevice->configRead32(offset + 8),
		         fPCIDevice->configRead32(offset + 12));
	}
}

bool QCA9377PCIe::probeBootloader()
{
	UInt32 socID = read32(kQCA9377SoCCoreBase + kRegSOCChipID);
	WIFI_LOG("SOC chip ID @ BAR0+0x%x = 0x%08x",
	         kQCA9377SoCCoreBase + kRegSOCChipID, socID);
	if (socID == 0xffffffff || socID == 0) {
		WIFI_LOG("invalid SOC ID; check D0 power and BAR0 mapping");
		return false;
	}
	return true;
}

bool QCA9377PCIe::firmwareUploadEnabled()
{
	OSBoolean *enabled = OSDynamicCast(OSBoolean,
	                                   getProperty("QCAEnableFirmwareUpload"));
	return enabled && enabled->isTrue();
}

IOReturn QCA9377PCIe::getBoardIDFromOTP(const QCA9377FirmwareImage& firmware,
                                        bool *valid, UInt32 *boardID, UInt32 *chipID)
{
	*valid = false;
	*boardID = 0;
	*chipID = 0;
	if (!firmware.otp || !firmware.otpLength)
		return kIOReturnSuccess;

	IOReturn result = fBMI.fastDownload(kQCAPatchLoadAddress,
	                                    firmware.otp, firmware.otpLength);
	if (result != kIOReturnSuccess)
		return result;

	UInt32 otpResult = 0;
	result = fBMI.execute(kQCAPatchLoadAddress, 0x10, &otpResult); // EEPROM board ID
	if (result != kIOReturnSuccess)
		return result;

	UInt32 board = (otpResult & 0x7c00) >> 10;
	UInt32 chip = (otpResult & 0x18000) >> 15;
	WIFI_LOG("OTP board query: result=0x%08x board=%u chip=%u", otpResult, board, chip);
	if ((otpResult & 0xff) != 0 || board == 0)
		return kIOReturnSuccess; // no OTP board ID; use PCI subsystem fallback

	*valid = true;
	*boardID = board;
	*chipID = chip;
	return kIOReturnSuccess;
}

IOReturn QCA9377PCIe::selectBoardData(const QCA9377FirmwareImage& firmware,
                                      bool idsValid, UInt32 boardID, UInt32 chipID,
                                      const UInt8 **data, UInt32 *length)
{
	char name[160];
	if (idsValid) {
		snprintf(name, sizeof(name), "bus=pci,bmi-chip-id=%u,bmi-board-id=%u",
		         chipID, boardID);
	} else {
		UInt16 vendor = fPCIDevice->configRead16(kIOPCIConfigVendorID);
		UInt16 device = fPCIDevice->configRead16(kIOPCIConfigDeviceID);
		UInt16 subVendor = fPCIDevice->configRead16(0x2c);
		UInt16 subDevice = fPCIDevice->configRead16(0x2e);
		snprintf(name, sizeof(name),
		         "bus=pci,vendor=%04x,device=%04x,subsystem-vendor=%04x,subsystem-device=%04x",
		         vendor, device, subVendor, subDevice);
	}

	const char *names[] = { name };
	const char *matched = NULL;
	return QCAFirmware::selectBoardData(qca9377_board_2, qca9377_board_2_len,
	                                    names, 1, data, length, &matched);
}

IOReturn QCA9377PCIe::downloadBoardData(const UInt8 *data, UInt32 length)
{
	if (!data || !length)
		return kIOReturnBadArgument;

	// QCA9377 has no extended board data, but ath10k still validates the
	// optional address before downloading the ordinary board segment.
	UInt32 extendedAddress = 0;
	IOReturn result = fBMI.readHI(kHIBoardExtData, &extendedAddress);
	if (result != kIOReturnSuccess)
		return result;
	if (extendedAddress && length != kQCA9377BoardDataSize) {
		WIFI_LOG("unexpected extended board address 0x%x with data len %u",
		         extendedAddress, length);
		return kIOReturnBadArgument;
	}

	UInt32 boardAddress = 0;
	result = fBMI.readHI(kHIBoardData, &boardAddress);
	if (result != kIOReturnSuccess || !boardAddress)
		return result == kIOReturnSuccess ? kIOReturnIOError : result;

	UInt32 writeLength = length < kQCA9377BoardDataSize ? length : kQCA9377BoardDataSize;
	WIFI_LOG("writing board data to target 0x%x (%u bytes)", boardAddress, writeLength);
	result = fBMI.writeMemory(boardAddress, data, writeLength);
	if (result != kIOReturnSuccess)
		return result;
	return fBMI.writeHI(kHIBoardDataInitialized, 1);
}

IOReturn QCA9377PCIe::downloadAndRunOTP(const QCA9377FirmwareImage& firmware)
{
	if (!firmware.otp || !firmware.otpLength) {
		WIFI_LOG("no OTP image; calibration may be incomplete");
		return kIOReturnSuccess;
	}

	IOReturn result = fBMI.fastDownload(kQCAPatchLoadAddress,
	                                    firmware.otp, firmware.otpLength);
	if (result != kIOReturnSuccess)
		return result;

	UInt32 otpResult = 0;
	result = fBMI.execute(kQCAPatchLoadAddress, 0, &otpResult);
	if (result != kIOReturnSuccess)
		return result;
	if (otpResult != 0 && !firmware.hasFeature(7)) { // IGNORE_OTP_RESULT
		WIFI_LOG("OTP calibration failed: 0x%x", otpResult);
		return kIOReturnIOError;
	}
	return kIOReturnSuccess;
}

bool QCA9377PCIe::bootFirmware()
{
	QCA9377FirmwareImage firmware;
	IOReturn result = QCAFirmware::parse(qca9377_firmware_5,
	                                     qca9377_firmware_5_len, &firmware);
	if (result != kIOReturnSuccess) {
		WIFI_LOG("firmware-5.bin parse failed: 0x%x", result);
		setProperty("QCAFirmwareState", "invalid-firmware");
		return false;
	}

	fCE.attach(fRegs, fBAR0->getLength());
	if (!fCE.allocate() || !fCE.resetAndConfigure()) {
		setProperty("QCAFirmwareState", "ce-reset-failed");
		return false;
	}
	fBMI.attach(&fCE);

	QCA9377TargetInfo target;
	result = fBMI.getTargetInfo(&target);
	if (result != kIOReturnSuccess) {
		setProperty("QCAFirmwareState", "bmi-target-info-failed");
		return false;
	}
	if (target.version != 0x05020000 && target.version != 0x05020001) {
		WIFI_LOG("unexpected target version 0x%08x; refusing QCA9377 firmware",
		         target.version);
		setProperty("QCAFirmwareState", "wrong-target");
		return false;
	}

	bool idsValid = false;
	UInt32 boardID = 0, chipID = 0;
	result = getBoardIDFromOTP(firmware, &idsValid, &boardID, &chipID);
	if (result != kIOReturnSuccess)
		return false;

	const UInt8 *boardData = NULL;
	UInt32 boardLength = 0;
	result = selectBoardData(firmware, idsValid, boardID, chipID,
	                         &boardData, &boardLength);
	if (result != kIOReturnSuccess) {
		WIFI_LOG("no matching board data: 0x%x", result);
		setProperty("QCAFirmwareState", "board-data-not-found");
		return false;
	}

	result = fBMI.configureTarget();
	if (result == kIOReturnSuccess && firmware.hasFeature(9))
		result = fBMI.writeHI(kHISkipClockInit, 1);
	if (result == kIOReturnSuccess)
		result = downloadBoardData(boardData, boardLength);
	if (result == kIOReturnSuccess)
		result = downloadAndRunOTP(firmware);
	if (result != kIOReturnSuccess) {
		WIFI_LOG("calibration/board download failed: 0x%x", result);
		setProperty("QCAFirmwareState", "calibration-failed");
		return false;
	}

	WIFI_LOG("uploading main firmware image (%u bytes)", firmware.imageLength);
	result = fBMI.fastDownload(kQCAPatchLoadAddress,
	                           firmware.image, firmware.imageLength);
	if (result == kIOReturnSuccess)
		result = fBMI.disableUART();
	if (result != kIOReturnSuccess) {
		setProperty("QCAFirmwareState", "firmware-upload-failed");
		return false;
	}

	fFirmwareUploaded = true;
	setProperty("QCAFirmwareState", "uploaded-awaiting-htc");
	setProperty("QCATargetVersion", target.version, 32);
	WIFI_LOG("stage 2 upload complete; BMI_DONE deferred until HTC is implemented");
	return true;
}
