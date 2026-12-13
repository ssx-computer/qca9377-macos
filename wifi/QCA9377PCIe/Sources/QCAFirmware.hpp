// SPDX-License-Identifier: ISC
/* ath10k firmware-N.bin and board-2.bin container parsers. */

#ifndef QCA9377_FIRMWARE_HPP
#define QCA9377_FIRMWARE_HPP

#include <IOKit/IOTypes.h>

struct QCA9377FirmwareImage {
	const UInt8 *image;
	UInt32       imageLength;
	const UInt8 *otp;
	UInt32       otpLength;
	UInt8        features[32];
	UInt32       wmiVersion;
	UInt32       httVersion;
	char         version[64];

	bool hasFeature(UInt32 bit) const
	{
		return bit < 256 && (features[bit / 8] & (1U << (bit % 8))) != 0;
	}
};

class QCAFirmware {
public:
	static IOReturn parse(const UInt8 *data, UInt32 length,
	                      QCA9377FirmwareImage *image);

	// Search board-2.bin in the same order as ath10k: exact name first,
	// then its two fallback names. Returned data points into the blob.
	static IOReturn selectBoardData(const UInt8 *board2, UInt32 board2Length,
	                                const char *const names[], UInt32 nameCount,
	                                const UInt8 **boardData, UInt32 *boardLength,
	                                const char **matchedName);
};

#endif
