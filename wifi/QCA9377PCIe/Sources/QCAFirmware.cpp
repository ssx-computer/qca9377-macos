// SPDX-License-Identifier: ISC
#include "QCAFirmware.hpp"

#include <IOKit/IOLib.h>
#include <libkern/OSByteOrder.h>
#include <libkern/libkern.h>

#define FW_LOG(fmt, ...) IOLog("QCA9377-WiFi: " fmt "\n", ##__VA_ARGS__)

static UInt32 FWRead32(const UInt8 *where)
{
	UInt32 little;
	memcpy(&little, where, sizeof(little));
	return OSSwapLittleToHostInt32(little);
}

struct QCAIE {
	UInt32       id;
	UInt32       length;
	const UInt8 *data;
};

// Returns success with ie.data == NULL at the end of a container.
static IOReturn nextIE(const UInt8 **cursor, UInt32 *remaining, QCAIE *ie)
{
	memset(ie, 0, sizeof(*ie));
	if (*remaining <= 8)
		return kIOReturnSuccess;

	const UInt8 *p = *cursor;
	UInt32 id = FWRead32(p);
	UInt32 length = FWRead32(p + 4);
	*cursor += 8;
	*remaining -= 8;

	UInt32 padded = (length + 3) & ~3U;
	if (length > *remaining || padded < length || padded > *remaining)
		return kIOReturnIOError;

	ie->id = id;
	ie->length = length;
	ie->data = *cursor;
	*cursor += padded;
	*remaining -= padded;
	return kIOReturnSuccess;
}

IOReturn QCAFirmware::parse(const UInt8 *data, UInt32 length,
                            QCA9377FirmwareImage *image)
{
	if (!data || !image)
		return kIOReturnBadArgument;
	memset(image, 0, sizeof(*image));

	static const char magic[] = "QCA-ATH10K";
	const UInt32 magicLength = 12; // strlen + NUL, aligned to 4
	if (length < magicLength || memcmp(data, magic, 11) != 0)
		return kIOReturnBadArgument;
	data += magicLength;
	length -= magicLength;

	for (;;) {
		QCAIE ie;
		IOReturn result = nextIE(&data, &length, &ie);
		if (result != kIOReturnSuccess)
			return result;
		if (!ie.data)
			break;

		switch (ie.id) {
		case 0: // ATH10K_FW_IE_FW_VERSION
			if (ie.length < sizeof(image->version)) {
				memcpy(image->version, ie.data, ie.length);
				image->version[ie.length] = 0;
			}
			break;
		case 2: // ATH10K_FW_IE_FEATURES
			memcpy(image->features, ie.data,
			       ie.length < sizeof(image->features) ? ie.length : sizeof(image->features));
			break;
		case 3: // ATH10K_FW_IE_FW_IMAGE
			image->image = ie.data;
			image->imageLength = ie.length;
			break;
		case 4: // ATH10K_FW_IE_OTP_IMAGE
			image->otp = ie.data;
			image->otpLength = ie.length;
			break;
		case 5: // ATH10K_FW_IE_WMI_OP_VERSION
			if (ie.length == 4)
				image->wmiVersion = FWRead32(ie.data);
			break;
		case 6: // ATH10K_FW_IE_HTT_OP_VERSION
			if (ie.length == 4)
				image->httVersion = FWRead32(ie.data);
			break;
		default:
			break;
		}
	}

	if (!image->image || !image->imageLength)
		return kIOReturnNoMedia;
	if (image->hasFeature(19)) { // ATH10K_FW_FEATURE_NON_BMI
		FW_LOG("firmware requests NON_BMI mode; this loader only supports BMI");
		return kIOReturnUnsupported;
	}

	FW_LOG("firmware parsed: version='%s' image=%u OTP=%u WMI=%u HTT=%u",
	       image->version, image->imageLength, image->otpLength,
	       image->wmiVersion, image->httVersion);
	return kIOReturnSuccess;
}

static IOReturn parseBoardIE(const UInt8 *data, UInt32 length, const char *name,
                             const UInt8 **boardData, UInt32 *boardLength)
{
	bool nameMatched = false;
	const size_t nameLength = strlen(name);

	for (;;) {
		QCAIE ie;
		IOReturn result = nextIE(&data, &length, &ie);
		if (result != kIOReturnSuccess)
			return result;
		if (!ie.data)
			break;

		if (ie.id == 0) { // ATH10K_BD_IE_BOARD_NAME
			nameMatched = ie.length == nameLength &&
				memcmp(ie.data, name, nameLength) == 0;
		} else if (ie.id == 1 && nameMatched) { // ATH10K_BD_IE_BOARD_DATA
			*boardData = ie.data;
			*boardLength = ie.length;
			return kIOReturnSuccess;
		}
	}
	return kIOReturnNotFound;
}

static IOReturn searchBoard(const UInt8 *data, UInt32 length, const char *name,
                            const UInt8 **boardData, UInt32 *boardLength)
{
	for (;;) {
		QCAIE ie;
		IOReturn result = nextIE(&data, &length, &ie);
		if (result != kIOReturnSuccess)
			return result;
		if (!ie.data)
			break;
		if (ie.id != 0) // ATH10K_BD_IE_BOARD; EXT is not used by QCA9377
			continue;

		result = parseBoardIE(ie.data, ie.length, name, boardData, boardLength);
		if (result != kIOReturnNotFound)
			return result;
	}
	return kIOReturnNotFound;
}

IOReturn QCAFirmware::selectBoardData(const UInt8 *board2, UInt32 board2Length,
                                      const char *const names[], UInt32 nameCount,
                                      const UInt8 **boardData, UInt32 *boardLength,
                                      const char **matchedName)
{
	if (!board2 || !names || !boardData || !boardLength)
		return kIOReturnBadArgument;

	static const char magic[] = "QCA-ATH10K-BOARD";
	const UInt32 magicLength = 20; // 16 chars + NUL, aligned to 4
	if (board2Length < magicLength || memcmp(board2, magic, 17) != 0)
		return kIOReturnBadArgument;
	board2 += magicLength;
	board2Length -= magicLength;

	for (UInt32 i = 0; i < nameCount; i++) {
		if (!names[i])
			continue;
		IOReturn result = searchBoard(board2, board2Length, names[i],
		                              boardData, boardLength);
		if (result == kIOReturnSuccess) {
			if (matchedName)
				*matchedName = names[i];
			FW_LOG("board data matched '%s', %u bytes", names[i], *boardLength);
			return kIOReturnSuccess;
		}
		if (result != kIOReturnNotFound)
			return result;
	}
	return kIOReturnNotFound;
}
