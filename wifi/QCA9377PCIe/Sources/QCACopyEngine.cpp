// SPDX-License-Identifier: ISC
/*
 * Copy Engine 0/1 (BMI) and 7 (diagnostic window).
 *
 * This is a synchronous, polling-only port. It deliberately runs before HTC
 * and before interrupts are enabled, matching ath10k's boot-time use of CE.
 */

#include "QCACopyEngine.hpp"
#include "QCA9377Regs.hpp"

#include <IOKit/IOLib.h>
#include <kern/task.h>
#include <libkern/OSAtomic.h>
#include <libkern/OSByteOrder.h>
#include <libkern/libkern.h>
#include <stdint.h>

#define CE_LOG(fmt, ...) IOLog("QCA9377-WiFi: " fmt "\n", ##__VA_ARGS__)

static const UInt32 kBMIMaxCommandBuffer = 256 + 12;
static const UInt32 kDiagTransferLimit   = 2048;

struct QCA9377TargetCEConfig {
	UInt32 pipeNumber;
	UInt32 pipeDirection;
	UInt32 entries;
	UInt32 maxBytes;
	UInt32 flags;
	UInt32 reserved;
} __attribute__((packed));

struct QCA9377ServiceToPipe {
	UInt32 serviceID;
	UInt32 pipeDirection;
	UInt32 pipeNumber;
} __attribute__((packed));

// pci_target_ce_config_wlan, including the QCA9377 CE5 override.
static const QCA9377TargetCEConfig kTargetCEConfig[7] = {
	{ 0, 2, 32,  256, 0, 0 },
	{ 1, 1, 32, 2048, 0, 0 },
	{ 2, 1, 64, 2048, 0, 0 },
	{ 3, 2, 32, 2048, 0, 0 },
	{ 4, 2, 256, 256, 0, 0 },
	{ 5, 2, 32, 2048, 0, 0 }, // QCA9377: OUT, not the generic IN/512
	{ 6, 3, 32, 4096, 0, 0 },
};

static const QCA9377ServiceToPipe kServiceToPipe[] = {
	{ 0x0104, 2, 3 }, { 0x0104, 1, 2 }, // WMI_DATA_VO
	{ 0x0102, 2, 3 }, { 0x0102, 1, 2 }, // WMI_DATA_BK
	{ 0x0101, 2, 3 }, { 0x0101, 1, 2 }, // WMI_DATA_BE
	{ 0x0103, 2, 3 }, { 0x0103, 1, 2 }, // WMI_DATA_VI
	{ 0x0100, 2, 3 }, { 0x0100, 1, 2 }, // WMI_CONTROL
	{ 0x0001, 2, 0 }, { 0x0001, 1, 1 }, // RSVD_CTRL
	{ 0xfe00, 2, 0 }, { 0xfe00, 1, 1 }, // TEST_RAW_STREAMS
	{ 0x0300, 2, 4 }, { 0x0300, 1, 1 }, // HTT_DATA_MSG; QCA9377 RX override
	{ 0x0000, 0, 0 },
};

QCACopyEngine::QCACopyEngine()
	: fRegisters(NULL), fBARLength(0), fAllocated(false), fReady(false)
{
	memset(fPipes, 0, sizeof(fPipes));
	memset(&fDiagBuffer, 0, sizeof(fDiagBuffer));
	memset(&fBMIRequest, 0, sizeof(fBMIRequest));
	memset(&fBMIResponse, 0, sizeof(fBMIResponse));
}

QCACopyEngine::~QCACopyEngine()
{
	shutdown();
}

void QCACopyEngine::attach(volatile UInt32 *registers, UInt64 barLength)
{
	fRegisters = registers;
	fBARLength = barLength;
}

UInt32 QCACopyEngine::read32(UInt32 address)
{
	if (!fRegisters || address + sizeof(UInt32) > fBARLength)
		return 0xffffffff;
	return OSReadLittleInt32((volatile void *)fRegisters, address);
}

void QCACopyEngine::write32(UInt32 address, UInt32 value)
{
	if (!fRegisters || address + sizeof(UInt32) > fBARLength)
		return;
	OSWriteLittleInt32((volatile void *)fRegisters, address, value);
}

bool QCACopyEngine::allocateDMA(QCA9377DMABuffer *buffer, IOByteCount capacity)
{
	memset(buffer, 0, sizeof(*buffer));
	buffer->capacity = capacity;
	buffer->memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
		kernel_task,
		kIOMemoryPhysicallyContiguous | kIODirectionInOut,
		capacity,
		0x00000000ffffffffULL);
	if (!buffer->memory)
		return false;

	if (buffer->memory->prepare(kIODirectionInOut) != kIOReturnSuccess) {
		freeDMA(buffer);
		return false;
	}

	IOByteCount segmentLength = 0;
	IOPhysicalAddress physical = buffer->memory->getPhysicalSegment(0, &segmentLength);
	buffer->vaddr = (UInt8 *)buffer->memory->getBytesNoCopy();
	if (!buffer->vaddr || segmentLength < capacity || physical > 0xffffffffULL ||
	    physical + capacity > 0x100000000ULL ||
	    ((uintptr_t)buffer->vaddr & 7) || (physical & 7)) {
		CE_LOG("invalid DMA buffer phys=0x%llx segment=%llu",
		       (unsigned long long)physical,
		       (unsigned long long)segmentLength);
		freeDMA(buffer);
		return false;
	}

	buffer->paddr = (UInt32)physical;
	memset(buffer->vaddr, 0, capacity);
	return true;
}

void QCACopyEngine::freeDMA(QCA9377DMABuffer *buffer)
{
	if (buffer->memory) {
		buffer->memory->complete(kIODirectionInOut);
		buffer->memory->release();
	}
	memset(buffer, 0, sizeof(*buffer));
}

bool QCACopyEngine::allocateRing(QCA9377CEPipe *pipe, bool source, UInt32 count)
{
	QCA9377CERing *ring = source ? &pipe->source : &pipe->destination;
	if (!count || (count & (count - 1)))
		return false;
	if (!allocateDMA(&ring->dma, count * sizeof(QCA9377CEDescriptor)))
		return false;

	ring->descriptors = (QCA9377CEDescriptor *)ring->dma.vaddr;
	ring->count = count;
	ring->mask = count - 1;
	ring->swIndex = 0;
	ring->writeIndex = 0;
	ring->hwIndex = 0;
	return true;
}

bool QCACopyEngine::allocate()
{
	if (fAllocated)
		return true;
	if (!fRegisters)
		return false;

	// CE0: 16 source entries / 256-byte BMI commands.
	fPipes[0].controlAddress = QCA9377CEBase(0);
	fPipes[0].sourceSizeMax = 256;
	fPipes[0].hasSource = true;
	if (!allocateRing(&fPipes[0], true, 16))
		goto fail;

	// CE1: destination ring. Only one BMI response is outstanding at a time,
	// but use ath10k's real 512-entry host ring layout.
	fPipes[1].controlAddress = QCA9377CEBase(1);
	fPipes[1].sourceSizeMax = 2048;
	fPipes[1].hasDestination = true;
	if (!allocateRing(&fPipes[1], false, 512))
		goto fail;

	// CE7: two source and two destination entries, polling-only diagnostics.
	fPipes[7].controlAddress = QCA9377CEBase(7);
	fPipes[7].sourceSizeMax = kDiagTransferLimit;
	fPipes[7].hasSource = true;
	fPipes[7].hasDestination = true;
	if (!allocateRing(&fPipes[7], true, 2) ||
	    !allocateRing(&fPipes[7], false, 2))
		goto fail;

	if (!allocateDMA(&fDiagBuffer, kDiagTransferLimit) ||
	    !allocateDMA(&fBMIRequest, kBMIMaxCommandBuffer) ||
	    !allocateDMA(&fBMIResponse, kBMIMaxCommandBuffer))
		goto fail;

	fAllocated = true;
	CE_LOG("CE DMA allocated: CE0 src phys=0x%x CE1 dst phys=0x%x CE7 phys=0x%x",
	       fPipes[0].source.dma.paddr, fPipes[1].destination.dma.paddr,
	       fPipes[7].source.dma.paddr);
	return true;

fail:
	shutdown();
	return false;
}

void QCACopyEngine::shutdown()
{
	if (fRegisters && fAllocated) {
		disableInterrupts();
		coldReset(); // stop target DMA before releasing its buffers
	}

	for (UInt32 i = 0; i < 8; i++) {
		freeDMA(&fPipes[i].source.dma);
		freeDMA(&fPipes[i].destination.dma);
		fPipes[i].source.descriptors = NULL;
		fPipes[i].destination.descriptors = NULL;
	}
	freeDMA(&fDiagBuffer);
	freeDMA(&fBMIRequest);
	freeDMA(&fBMIResponse);
	fAllocated = false;
	fReady = false;
}

bool QCACopyEngine::forceWake()
{
	write32(kQCA9377PCIeLocalBase + kRegPCIeSOCWake, kPCIeSOCWakeMask);
	UInt32 elapsed = 0;
	UInt32 delay = 5;
	while (elapsed < 100000) {
		UInt32 state = read32(kQCA9377PCIeLocalBase + kRegRTCState);
		if ((state & kRTCStateMask) == kRTCStateOn)
			return true;
		IODelay(delay);
		elapsed += delay;
		if (delay < 50)
			delay += 5;
	}
	CE_LOG("target wake timeout");
	return false;
}

bool QCACopyEngine::coldReset()
{
	UInt32 address = kQCA9377PCIeLocalBase + kRegSOCGlobalReset;
	UInt32 value = read32(address);
	if (value == 0xffffffff)
		return false;
	write32(address, value | 1);
	IOSleep(20);
	write32(address, value & ~1U);
	IOSleep(20);
	return true;
}

void QCACopyEngine::disableInterrupts()
{
	writeCore(kRegPCIeIntrEnable, 0);
	for (UInt32 i = 0; i < 8; i++) {
		UInt32 ctrl = QCA9377CEBase(i);
		UInt32 value = read32(ctrl + kCEHostIE);
		write32(ctrl + kCEHostIE, value & ~kCEHostIECopyComplete);
		value = read32(ctrl + kCEHostWM);
		write32(ctrl + kCEHostWM, value & ~kCEHostWMMask);
		value = read32(ctrl + kCEMiscIE);
		write32(ctrl + kCEMiscIE, value & ~kCEMiscErrorMask);
	}
}

bool QCACopyEngine::waitForTargetInit(UInt32 timeoutMS)
{
	for (UInt32 elapsed = 0; elapsed < timeoutMS; elapsed += 10) {
		UInt32 value = read32(kQCA9377FWIndicator);
		if (value & kFWIndEventPending) {
			CE_LOG("target crashed during init, indicator=0x%08x", value);
			return false;
		}
		if (value & kFWIndInitialized)
			return true;
		IOSleep(10);
	}
	CE_LOG("target init timeout, indicator=0x%08x", read32(kQCA9377FWIndicator));
	return false;
}

void QCACopyEngine::initializeSourceRing(UInt32 ceID)
{
	QCA9377CEPipe *pipe = &fPipes[ceID];
	QCA9377CERing *ring = &pipe->source;
	UInt32 ctrl = pipe->controlAddress;

	memset(ring->descriptors, 0, ring->dma.capacity);
	ring->swIndex = read32(ctrl + kCECurrentSourceRead) & ring->mask;
	ring->hwIndex = ring->swIndex;
	ring->writeIndex = read32(ctrl + kCESourceWriteIndex) & ring->mask;

	write32(ctrl + kCESourceBase, ring->dma.paddr);
	write32(ctrl + kCESourceSize, ring->count);
	UInt32 ctrl1 = read32(ctrl + kCECtrl1);
	ctrl1 &= ~kCECtrl1DmaxMask;
	ctrl1 |= pipe->sourceSizeMax & kCECtrl1DmaxMask;
	ctrl1 &= ~kCECtrl1SourceSwapMask;
	write32(ctrl + kCECtrl1, ctrl1);
	write32(ctrl + kCESourceWatermark, ring->count); // low=0, high=nentries
}

void QCACopyEngine::initializeDestinationRing(UInt32 ceID)
{
	QCA9377CEPipe *pipe = &fPipes[ceID];
	QCA9377CERing *ring = &pipe->destination;
	UInt32 ctrl = pipe->controlAddress;

	memset(ring->descriptors, 0, ring->dma.capacity);
	ring->swIndex = read32(ctrl + kCECurrentDestRead) & ring->mask;
	ring->writeIndex = read32(ctrl + kCEDestWriteIndex) & ring->mask;

	write32(ctrl + kCEDestBase, ring->dma.paddr);
	write32(ctrl + kCEDestSize, ring->count);
	UInt32 ctrl1 = read32(ctrl + kCECtrl1);
	ctrl1 &= ~kCECtrl1DestSwapMask;
	write32(ctrl + kCECtrl1, ctrl1);
	write32(ctrl + kCEDestWatermark, ring->count);
}

void QCACopyEngine::initializePipes()
{
	initializeSourceRing(0);
	initializeDestinationRing(1);
	initializeSourceRing(7);
	initializeDestinationRing(7);
}

void QCACopyEngine::warmResetSI0()
{
	UInt32 address = kQCA9377RTCSOCBase + kRegSOCResetControl;
	UInt32 value = read32(address);
	write32(address, value | kSOCResetSI0Mask);
	(void)read32(address);
	IOSleep(10);
	value = read32(address);
	write32(address, value & ~kSOCResetSI0Mask);
	(void)read32(address);
	IOSleep(10);
}

void QCACopyEngine::warmResetCPU()
{
	write32(kQCA9377FWIndicator, 0);
	UInt32 address = kQCA9377RTCSOCBase + kRegSOCResetControl;
	UInt32 value = read32(address);
	write32(address, value | kSOCResetCPUWarmMask);
}

void QCACopyEngine::warmResetCE()
{
	UInt32 address = kQCA9377RTCSOCBase + kRegSOCResetControl;
	UInt32 value = read32(address);
	write32(address, value | kSOCResetCEMask);
	IOSleep(10);
	write32(address, value & ~kSOCResetCEMask);
}

bool QCACopyEngine::warmReset()
{
	disableInterrupts();
	warmResetSI0();
	warmResetCPU();
	initializePipes();
	if (!waitForTargetInit(3000))
		return false;

	UInt32 lf = read32(kQCA9377RTCSOCBase + kRegSOCLFTimerControl0);
	write32(kQCA9377RTCSOCBase + kRegSOCLFTimerControl0,
	        lf & ~kSOCLFTimerEnableMask);
	warmResetCE();
	warmResetCPU();
	initializePipes();
	return waitForTargetInit(3000);
}

bool QCACopyEngine::resetAndConfigure()
{
	if (!fAllocated)
		return false;
	if (!forceWake() || !coldReset()) {
		CE_LOG("cold reset failed");
		return false;
	}
	if (!waitForTargetInit(3000)) {
		CE_LOG("no bootloader after cold reset");
		return false;
	}
	CE_LOG("bootloader initialized after cold reset");
	if (!warmReset()) {
		CE_LOG("warm reset failed");
		return false;
	}
	CE_LOG("warm reset complete");

	initializePipes();
	if (!configureEarlyTarget()) {
		CE_LOG("early target configuration failed");
		return false;
	}
	wakeTargetCPU();
	fReady = true;
	return true;
}

void QCACopyEngine::wakeTargetCPU()
{
	UInt32 value = readCore(kRegCoreCtrl);
	writeCore(kRegCoreCtrl, value | kCoreCtrlCPUIntrMask);
}

IOReturn QCACopyEngine::send(UInt32 ceID, UInt32 address, UInt32 length, UInt16 transferID)
{
	QCA9377CEPipe *pipe = &fPipes[ceID];
	QCA9377CERing *ring = &pipe->source;
	if (!pipe->hasSource || !length || length > pipe->sourceSizeMax)
		return kIOReturnBadArgument;

	if ((int)ringDelta(ring->mask, ring->writeIndex,
	                   (ring->swIndex - 1) & ring->mask) <= 0)
		return kIOReturnNoResources;

	QCA9377CEDescriptor descriptor;
	descriptor.address = OSSwapHostToLittleInt32(address);
	descriptor.nbytes = OSSwapHostToLittleInt16((UInt16)length);
	descriptor.flags = OSSwapHostToLittleInt16(
		(UInt16)(((UInt32)transferID << 2) & 0xfffc));
	ring->descriptors[ring->writeIndex] = descriptor;
	__sync_synchronize();

	ring->writeIndex = ringIncrement(ring->mask, ring->writeIndex);
	write32(pipe->controlAddress + kCESourceWriteIndex, ring->writeIndex);
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::postReceive(UInt32 ceID, UInt32 address)
{
	QCA9377CEPipe *pipe = &fPipes[ceID];
	QCA9377CERing *ring = &pipe->destination;
	if (!pipe->hasDestination)
		return kIOReturnBadArgument;
	if (ringDelta(ring->mask, ring->writeIndex,
	              (ring->swIndex - 1) & ring->mask) == 0)
		return kIOReturnNoResources;

	ring->descriptors[ring->writeIndex].address = OSSwapHostToLittleInt32(address);
	ring->descriptors[ring->writeIndex].nbytes = 0;
	__sync_synchronize();
	ring->writeIndex = ringIncrement(ring->mask, ring->writeIndex);
	write32(pipe->controlAddress + kCEDestWriteIndex, ring->writeIndex);
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::completeSend(UInt32 ceID)
{
	QCA9377CERing *ring = &fPipes[ceID].source;
	if (ring->hwIndex == ring->swIndex) {
		UInt32 hardware = read32(fPipes[ceID].controlAddress + kCECurrentSourceRead);
		if (hardware == 0xffffffff)
			return kIOReturnNoDevice;
		ring->hwIndex = hardware & ring->mask;
	}
	if (ring->hwIndex == ring->swIndex)
		return kIOReturnNotReady;

	ring->descriptors[ring->swIndex].nbytes = 0;
	ring->swIndex = ringIncrement(ring->mask, ring->swIndex);
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::completeReceive(UInt32 ceID, UInt32 *length)
{
	QCA9377CERing *ring = &fPipes[ceID].destination;
	QCA9377CEDescriptor *descriptor = &ring->descriptors[ring->swIndex];
	__sync_synchronize();
	UInt16 nbytes = OSSwapLittleToHostInt16(descriptor->nbytes);
	if (!nbytes)
		return kIOReturnNotReady;

	descriptor->nbytes = 0;
	ring->swIndex = ringIncrement(ring->mask, ring->swIndex);
	if (length)
		*length = nbytes;
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::waitSend(UInt32 ceID, UInt32 timeoutMS)
{
	for (UInt32 elapsed = 0; elapsed < timeoutMS; elapsed++) {
		IOReturn result = completeSend(ceID);
		if (result != kIOReturnNotReady)
			return result;
		IOSleep(1);
	}
	return kIOReturnTimeout;
}

IOReturn QCACopyEngine::waitReceive(UInt32 ceID, UInt32 *length, UInt32 timeoutMS)
{
	for (UInt32 elapsed = 0; elapsed < timeoutMS; elapsed++) {
		IOReturn result = completeReceive(ceID, length);
		if (result != kIOReturnNotReady)
			return result;
		IOSleep(1);
	}
	return kIOReturnTimeout;
}

UInt32 QCACopyEngine::targetCPUToCEAddress(UInt32 address)
{
	UInt32 value = (readCore(kRegCoreCtrl) & 0x7ff) << 21;
	value |= (address >= 0x100000) ? 0x100000 : 0;
	value |= address & 0x000fffff;
	return value;
}

IOReturn QCACopyEngine::diagReadMemory(UInt32 address, void *data, UInt32 length)
{
	if (!data && length)
		return kIOReturnBadArgument;
	UInt8 *output = (UInt8 *)data;
	UInt32 done = 0;

	while (done < length) {
		UInt32 chunk = length - done;
		if (chunk > kDiagTransferLimit)
			chunk = kDiagTransferLimit;
		UInt32 target = targetCPUToCEAddress(address + done);

		IOReturn result = postReceive(7, fDiagBuffer.paddr);
		if (result == kIOReturnSuccess)
			result = send(7, target, chunk, 0);
		if (result == kIOReturnSuccess)
			result = waitSend(7, 1000);
		UInt32 completed = 0;
		if (result == kIOReturnSuccess)
			result = waitReceive(7, &completed, 1000);
		if (result != kIOReturnSuccess || completed != chunk) {
			CE_LOG("diag read 0x%x len=%u failed ret=0x%x completed=%u",
			       address + done, chunk, result, completed);
			return result == kIOReturnSuccess ? kIOReturnIOError : result;
		}
		memcpy(output + done, fDiagBuffer.vaddr, chunk);
		done += chunk;
	}
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::diagWriteMemory(UInt32 address, const void *data, UInt32 length)
{
	if (!data && length)
		return kIOReturnBadArgument;
	const UInt8 *input = (const UInt8 *)data;
	UInt32 done = 0;

	while (done < length) {
		UInt32 chunk = length - done;
		if (chunk > kDiagTransferLimit)
			chunk = kDiagTransferLimit;
		memcpy(fDiagBuffer.vaddr, input + done, chunk);
		UInt32 target = targetCPUToCEAddress(address + done);

		IOReturn result = postReceive(7, target);
		if (result == kIOReturnSuccess)
			result = send(7, fDiagBuffer.paddr, chunk, 0);
		if (result == kIOReturnSuccess)
			result = waitSend(7, 1000);
		UInt32 completed = 0;
		if (result == kIOReturnSuccess)
			result = waitReceive(7, &completed, 1000);
		if (result != kIOReturnSuccess || completed != chunk) {
			CE_LOG("diag write 0x%x len=%u failed ret=0x%x completed=%u",
			       address + done, chunk, result, completed);
			return result == kIOReturnSuccess ? kIOReturnIOError : result;
		}
		done += chunk;
	}
	return kIOReturnSuccess;
}

IOReturn QCACopyEngine::diagRead32(UInt32 address, UInt32 *value)
{
	UInt32 raw = 0;
	IOReturn result = diagReadMemory(address, &raw, sizeof(raw));
	if (result == kIOReturnSuccess && value)
		*value = OSSwapLittleToHostInt32(raw);
	return result;
}

IOReturn QCACopyEngine::diagWrite32(UInt32 address, UInt32 value)
{
	UInt32 raw = OSSwapHostToLittleInt32(value);
	return diagWriteMemory(address, &raw, sizeof(raw));
}

bool QCACopyEngine::configureEarlyTarget()
{
	UInt32 state = 0, pipeConfig = 0, serviceMap = 0, flags = 0, value = 0;
	IOReturn result = diagRead32(QCAHostInterestItem(kHIInterconnectState), &state);
	if (result != kIOReturnSuccess || !state)
		return false;
	if (diagRead32(state + 0, &pipeConfig) != kIOReturnSuccess || !pipeConfig)
		return false;
	if (diagRead32(state + 4, &serviceMap) != kIOReturnSuccess || !serviceMap)
		return false;

	QCA9377TargetCEConfig configs[7];
	memcpy(configs, kTargetCEConfig, sizeof(configs));
	for (UInt32 i = 0; i < 7; i++) {
		configs[i].pipeNumber = OSSwapHostToLittleInt32(configs[i].pipeNumber);
		configs[i].pipeDirection = OSSwapHostToLittleInt32(configs[i].pipeDirection);
		configs[i].entries = OSSwapHostToLittleInt32(configs[i].entries);
		configs[i].maxBytes = OSSwapHostToLittleInt32(configs[i].maxBytes);
		configs[i].flags = OSSwapHostToLittleInt32(configs[i].flags);
		configs[i].reserved = OSSwapHostToLittleInt32(configs[i].reserved);
	}
	if (diagWriteMemory(pipeConfig, configs, sizeof(configs)) != kIOReturnSuccess)
		return false;

	QCA9377ServiceToPipe services[sizeof(kServiceToPipe) / sizeof(kServiceToPipe[0])];
	memcpy(services, kServiceToPipe, sizeof(services));
	for (UInt32 i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
		services[i].serviceID = OSSwapHostToLittleInt32(services[i].serviceID);
		services[i].pipeDirection = OSSwapHostToLittleInt32(services[i].pipeDirection);
		services[i].pipeNumber = OSSwapHostToLittleInt32(services[i].pipeNumber);
	}
	if (diagWriteMemory(serviceMap, services, sizeof(services)) != kIOReturnSuccess)
		return false;

	if (diagRead32(state + 32, &flags) != kIOReturnSuccess)
		return false;
	flags &= ~1U; // PCIE_CONFIG_FLAG_ENABLE_L1
	if (diagWrite32(state + 32, flags) != kIOReturnSuccess)
		return false;

	if (diagRead32(QCAHostInterestItem(kHIEarlyAlloc), &value) != kIOReturnSuccess)
		return false;
	value |= (0x6d8aU << 16) | kQCA9377IRAMBanks;
	if (diagWrite32(QCAHostInterestItem(kHIEarlyAlloc), value) != kIOReturnSuccess)
		return false;

	if (diagRead32(QCAHostInterestItem(kHIOptionFlag2), &value) != kIOReturnSuccess)
		return false;
	value |= 0x10; // HI_OPTION_EARLY_CFG_DONE
	if (diagWrite32(QCAHostInterestItem(kHIOptionFlag2), value) != kIOReturnSuccess)
		return false;

	CE_LOG("early config written: state=0x%x pipes=0x%x services=0x%x",
	       state, pipeConfig, serviceMap);
	return true;
}

IOReturn QCACopyEngine::exchangeBMI(const void *request, UInt32 requestLength,
                                    void *response, UInt32 *responseLength)
{
	if (!fReady || !request || !requestLength || requestLength > kBMIMaxCommandBuffer)
		return kIOReturnBadArgument;
	if (response && (!responseLength || !*responseLength ||
	                 *responseLength > kBMIMaxCommandBuffer))
		return kIOReturnBadArgument;

	memcpy(fBMIRequest.vaddr, request, requestLength);
	if (response) {
		memset(fBMIResponse.vaddr, 0, fBMIResponse.capacity);
		IOReturn result = postReceive(1, fBMIResponse.paddr);
		if (result != kIOReturnSuccess)
			return result;
	}

	IOReturn result = send(0, fBMIRequest.paddr, requestLength, 0xffff);
	if (result == kIOReturnSuccess)
		result = waitSend(0, 3000);
	if (result != kIOReturnSuccess) {
		CE_LOG("BMI send failed: 0x%x", result);
		return result;
	}
	if (!response)
		return kIOReturnSuccess;

	UInt32 completed = 0;
	result = waitReceive(1, &completed, 3000);
	if (result != kIOReturnSuccess) {
		CE_LOG("BMI response timeout/error: 0x%x", result);
		return result;
	}
	UInt32 copied = completed;
	if (copied > *responseLength)
		copied = *responseLength;
	memcpy(response, fBMIResponse.vaddr, copied);
	*responseLength = copied;
	return kIOReturnSuccess;
}
