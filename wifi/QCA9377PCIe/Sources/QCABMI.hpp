// SPDX-License-Identifier: ISC
/* Bootloader Messaging Interface, ported from Linux ath10k bmi.c. */

#ifndef QCA9377_BMI_HPP
#define QCA9377_BMI_HPP

#include "QCACopyEngine.hpp"

struct QCA9377TargetInfo {
	UInt32 version;
	UInt32 type;
};

class QCABMI {
public:
	QCABMI();
	void attach(QCACopyEngine *engine);

	IOReturn getTargetInfo(QCA9377TargetInfo *info);
	IOReturn readMemory(UInt32 address, void *data, UInt32 length);
	IOReturn writeMemory(UInt32 address, const void *data, UInt32 length);
	IOReturn execute(UInt32 address, UInt32 parameter, UInt32 *result);
	IOReturn fastDownload(UInt32 address, const void *data, UInt32 length);

	IOReturn readHI(UInt32 itemOffset, UInt32 *value);
	IOReturn writeHI(UInt32 itemOffset, UInt32 value);
	IOReturn configureTarget();
	IOReturn disableUART();
	IOReturn done();

	bool isDone() const { return fDone; }

private:
	IOReturn exchange(const void *request, UInt32 requestLength,
	                  void *response, UInt32 *responseLength);
	IOReturn lzStreamStart(UInt32 address);
	IOReturn lzData(const void *data, UInt32 length);

	QCACopyEngine *fCE;
	bool           fDone;
};

#endif
