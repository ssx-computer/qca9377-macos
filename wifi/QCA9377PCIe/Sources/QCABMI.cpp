// SPDX-License-Identifier: ISC
#include "QCABMI.hpp"
#include "QCA9377Regs.hpp"

#include <IOKit/IOLib.h>
#include <libkern/OSByteOrder.h>
#include <libkern/libkern.h>

#define BMI_LOG(fmt, ...) IOLog("QCA9377-WiFi: " fmt "\n", ##__VA_ARGS__)

static const UInt32 kBMIMaxDataSize = 256;
static const UInt32 kBMIMaxCommandBuffer = kBMIMaxDataSize + 12;

static const UInt32 kBMICmdDone            = 1;
static const UInt32 kBMICmdReadMemory      = 2;
static const UInt32 kBMICmdWriteMemory     = 3;
static const UInt32 kBMICmdExecute         = 4;
static const UInt32 kBMICmdGetTargetInfo   = 8;
static const UInt32 kBMICmdLZStreamStart   = 13;
static const UInt32 kBMICmdLZData          = 14;

static void BMIPut32(UInt8 *where, UInt32 value)
{
	UInt32 little = OSSwapHostToLittleInt32(value);
	memcpy(where, &little, sizeof(little));
}

static UInt32 BMIGet32(const UInt8 *where)
{
	UInt32 little;
	memcpy(&little, where, sizeof(little));
	return OSSwapLittleToHostInt32(little);
}

QCABMI::QCABMI()
	: fCE(NULL), fDone(false)
{
}

void QCABMI::attach(QCACopyEngine *engine)
{
	fCE = engine;
	fDone = false;
}

IOReturn QCABMI::exchange(const void *request, UInt32 requestLength,
                          void *response, UInt32 *responseLength)
{
	if (!fCE)
		return kIOReturnNotOpen;
	if (fDone)
		return kIOReturnBusy;
	return fCE->exchangeBMI(request, requestLength, response, responseLength);
}

IOReturn QCABMI::getTargetInfo(QCA9377TargetInfo *info)
{
	UInt8 command[4];
	UInt8 response[12];
	UInt32 responseLength = sizeof(response);
	memset(command, 0, sizeof(command));
	memset(response, 0, sizeof(response));
	BMIPut32(command + 0, kBMICmdGetTargetInfo);

	IOReturn result = exchange(command, sizeof(command), response, &responseLength);
	if (result != kIOReturnSuccess)
		return result;
	if (responseLength < sizeof(response))
		return kIOReturnIOError;

	if (info) {
		info->version = BMIGet32(response + 4);
		info->type = BMIGet32(response + 8);
	}
	BMI_LOG("BMI target info: version=0x%08x type=0x%08x",
	        BMIGet32(response + 4), BMIGet32(response + 8));
	return kIOReturnSuccess;
}

IOReturn QCABMI::readMemory(UInt32 address, void *data, UInt32 length)
{
	UInt8 *output = (UInt8 *)data;
	if (!output && length)
		return kIOReturnBadArgument;

	while (length) {
		UInt32 chunk = length < kBMIMaxDataSize ? length : kBMIMaxDataSize;
		UInt8 command[12];
		UInt8 response[kBMIMaxDataSize];
		UInt32 responseLength = chunk;
		memset(command, 0, sizeof(command));
		BMIPut32(command + 0, kBMICmdReadMemory);
		BMIPut32(command + 4, address);
		BMIPut32(command + 8, chunk);

		IOReturn result = exchange(command, sizeof(command), response, &responseLength);
		if (result != kIOReturnSuccess)
			return result;
		if (responseLength < chunk)
			return kIOReturnIOError;
		memcpy(output, response, chunk);
		output += chunk;
		address += chunk;
		length -= chunk;
	}
	return kIOReturnSuccess;
}

IOReturn QCABMI::writeMemory(UInt32 address, const void *data, UInt32 length)
{
	const UInt8 *input = (const UInt8 *)data;
	if (!input && length)
		return kIOReturnBadArgument;

	while (length) {
		UInt32 chunk = length;
		const UInt32 maximum = kBMIMaxDataSize - 12;
		if (chunk > maximum)
			chunk = maximum;
		UInt32 padded = (chunk + 3) & ~3U;

		UInt8 command[kBMIMaxCommandBuffer];
		memset(command, 0, sizeof(command));
		BMIPut32(command + 0, kBMICmdWriteMemory);
		BMIPut32(command + 4, address);
		BMIPut32(command + 8, padded);
		memcpy(command + 12, input, chunk);

		IOReturn result = exchange(command, 12 + padded, NULL, NULL);
		if (result != kIOReturnSuccess)
			return result;
		address += chunk;
		input += chunk;
		length -= chunk;
	}
	return kIOReturnSuccess;
}

IOReturn QCABMI::execute(UInt32 address, UInt32 parameter, UInt32 *resultValue)
{
	UInt8 command[12];
	UInt8 response[4];
	UInt32 responseLength = sizeof(response);
	memset(command, 0, sizeof(command));
	memset(response, 0, sizeof(response));
	BMIPut32(command + 0, kBMICmdExecute);
	BMIPut32(command + 4, address);
	BMIPut32(command + 8, parameter);

	IOReturn result = exchange(command, sizeof(command), response, &responseLength);
	if (result != kIOReturnSuccess)
		return result;
	if (responseLength < sizeof(response))
		return kIOReturnIOError;
	UInt32 value = BMIGet32(response);
	if (resultValue)
		*resultValue = value;
	BMI_LOG("BMI execute 0x%x param=0x%x -> 0x%08x", address, parameter, value);
	return kIOReturnSuccess;
}

IOReturn QCABMI::lzStreamStart(UInt32 address)
{
	UInt8 command[8];
	memset(command, 0, sizeof(command));
	BMIPut32(command + 0, kBMICmdLZStreamStart);
	BMIPut32(command + 4, address);
	return exchange(command, sizeof(command), NULL, NULL);
}

IOReturn QCABMI::lzData(const void *data, UInt32 length)
{
	const UInt8 *input = (const UInt8 *)data;
	if (length & 3)
		return kIOReturnBadArgument;

	while (length) {
		UInt32 chunk = length;
		const UInt32 maximum = kBMIMaxDataSize - 8;
		if (chunk > maximum)
			chunk = maximum;

		UInt8 command[kBMIMaxCommandBuffer];
		memset(command, 0, sizeof(command));
		BMIPut32(command + 0, kBMICmdLZData);
		BMIPut32(command + 4, chunk);
		memcpy(command + 8, input, chunk);

		IOReturn result = exchange(command, 8 + chunk, NULL, NULL);
		if (result != kIOReturnSuccess)
			return result;
		input += chunk;
		length -= chunk;
	}
	return kIOReturnSuccess;
}

IOReturn QCABMI::fastDownload(UInt32 address, const void *data, UInt32 length)
{
	if (!data || !length)
		return kIOReturnBadArgument;
	IOReturn result = lzStreamStart(address);
	if (result != kIOReturnSuccess)
		return result;

	UInt32 headLength = length & ~3U;
	UInt32 trailerLength = length - headLength;
	result = lzData(data, headLength);
	if (result != kIOReturnSuccess)
		return result;

	if (trailerLength) {
		UInt8 trailer[4] = { 0, 0, 0, 0 };
		memcpy(trailer, (const UInt8 *)data + headLength, trailerLength);
		result = lzData(trailer, sizeof(trailer));
		if (result != kIOReturnSuccess)
			return result;
	}

	// Close the stream and flush target caches, exactly as ath10k does.
	return lzStreamStart(0);
}

IOReturn QCABMI::readHI(UInt32 itemOffset, UInt32 *value)
{
	UInt32 raw = 0;
	IOReturn result = readMemory(QCAHostInterestItem(itemOffset), &raw, sizeof(raw));
	if (result == kIOReturnSuccess && value)
		*value = OSSwapLittleToHostInt32(raw);
	return result;
}

IOReturn QCABMI::writeHI(UInt32 itemOffset, UInt32 value)
{
	UInt32 raw = OSSwapHostToLittleInt32(value);
	return writeMemory(QCAHostInterestItem(itemOffset), &raw, sizeof(raw));
}

IOReturn QCABMI::configureTarget()
{
	IOReturn result = writeHI(kHIAppHostInterest, 2); // HTC_PROTOCOL_VERSION
	if (result != kIOReturnSuccess)
		return result;

	UInt32 option = 0;
	result = readHI(kHIOptionFlag, &option);
	if (result != kIOReturnSuccess)
		return result;
	option |= (1U << 9);  // one device
	option |= (2U << 12); // HI_OPTION_FW_MODE_AP, as in ath10k
	option |= (1U << 3);  // globally unique MAC address method
	result = writeHI(kHIOptionFlag, option);
	if (result != kIOReturnSuccess)
		return result;

	result = writeHI(kHIBE, 0);
	if (result != kIOReturnSuccess)
		return result;
	result = writeHI(kHIFWSwap, 0);
	if (result != kIOReturnSuccess)
		return result;
	return writeHI(kHIHCIPwrMgmtParamsExt, 0x0042);
}

IOReturn QCABMI::disableUART()
{
	return writeHI(kHISerialEnable, 0);
}

IOReturn QCABMI::done()
{
	UInt8 command[4];
	memset(command, 0, sizeof(command));
	BMIPut32(command + 0, kBMICmdDone);
	IOReturn result = exchange(command, sizeof(command), NULL, NULL);
	if (result == kIOReturnSuccess)
		fDone = true;
	return result;
}
