// SPDX-License-Identifier: ISC
/*
 * QCA9377 Copy Engine transport for diagnostic access and BMI.
 * Ported from Linux ath10k ce.c / pci.c (QCA6174 register layout).
 */

#ifndef QCA9377_COPY_ENGINE_HPP
#define QCA9377_COPY_ENGINE_HPP

#include <IOKit/IOTypes.h>
#include <IOKit/IOBufferMemoryDescriptor.h>

struct QCA9377DMABuffer {
	IOBufferMemoryDescriptor *memory;
	UInt8                   *vaddr;
	UInt32                   paddr;
	IOByteCount              capacity;
};

struct QCA9377CEDescriptor {
	UInt32 address;
	UInt16 nbytes;
	UInt16 flags;
} __attribute__((packed));

struct QCA9377CERing {
	QCA9377DMABuffer    dma;
	QCA9377CEDescriptor *descriptors;
	UInt32               count;
	UInt32               mask;
	UInt32               swIndex;
	UInt32               writeIndex;
	UInt32               hwIndex;
};

struct QCA9377CEPipe {
	QCA9377CERing source;
	QCA9377CERing destination;
	UInt32        controlAddress;
	UInt32        sourceSizeMax;
	bool          hasSource;
	bool          hasDestination;
};

class QCACopyEngine {
public:
	QCACopyEngine();
	~QCACopyEngine();

	void attach(volatile UInt32 *registers, UInt64 barLength);
	bool allocate();
	void shutdown();

	// Cold + warm reset, CE0/1/7 setup and early target configuration.
	bool resetAndConfigure();
	void wakeTargetCPU();

	UInt32 read32(UInt32 address);
	void   write32(UInt32 address, UInt32 value);
	UInt32 readCore(UInt32 offset) { return read32(0x0003a000 + offset); }
	void   writeCore(UInt32 offset, UInt32 value) { write32(0x0003a000 + offset, value); }

	IOReturn diagRead32(UInt32 address, UInt32 *value);
	IOReturn diagWrite32(UInt32 address, UInt32 value);
	IOReturn diagReadMemory(UInt32 address, void *data, UInt32 length);
	IOReturn diagWriteMemory(UInt32 address, const void *data, UInt32 length);

	// Synchronous BMI exchange over CE0 (host->target) and CE1 (target->host).
	IOReturn exchangeBMI(const void *request, UInt32 requestLength,
	                     void *response, UInt32 *responseLength);

private:
	bool allocateDMA(QCA9377DMABuffer *buffer, IOByteCount capacity);
	void freeDMA(QCA9377DMABuffer *buffer);
	bool allocateRing(QCA9377CEPipe *pipe, bool source, UInt32 count);

	void initializePipes();
	void initializeSourceRing(UInt32 ceID);
	void initializeDestinationRing(UInt32 ceID);

	IOReturn send(UInt32 ceID, UInt32 address, UInt32 length, UInt16 transferID);
	IOReturn postReceive(UInt32 ceID, UInt32 address);
	IOReturn completeSend(UInt32 ceID);
	IOReturn completeReceive(UInt32 ceID, UInt32 *length);
	IOReturn waitSend(UInt32 ceID, UInt32 timeoutMS);
	IOReturn waitReceive(UInt32 ceID, UInt32 *length, UInt32 timeoutMS);

	bool forceWake();
	bool coldReset();
	bool warmReset();
	void warmResetCPU();
	void warmResetSI0();
	void warmResetCE();
	bool waitForTargetInit(UInt32 timeoutMS);
	void disableInterrupts();
	bool configureEarlyTarget();
	UInt32 targetCPUToCEAddress(UInt32 address);

	static UInt32 ringDelta(UInt32 mask, UInt32 from, UInt32 to)
	{
		return (to - from) & mask;
	}
	static UInt32 ringIncrement(UInt32 mask, UInt32 index)
	{
		return (index + 1) & mask;
	}

	volatile UInt32 *fRegisters;
	UInt64           fBARLength;
	QCA9377CEPipe    fPipes[8];
	QCA9377DMABuffer fDiagBuffer;
	QCA9377DMABuffer fBMIRequest;
	QCA9377DMABuffer fBMIResponse;
	bool             fAllocated;
	bool             fReady;
};

#endif
