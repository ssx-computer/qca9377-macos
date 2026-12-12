//
//  HCIUSB.cpp
//

#include "HCIUSB.hpp"

#include <kern/task.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/usb/IOUSBHostFamilyDefinitions.h>

#define QCA_LOG(fmt, ...) IOLog("QCA9377-BT: " fmt "\n", ##__VA_ARGS__)

HCIUSB::HCIUSB()
	: fDevice(NULL), fInterface(NULL), fEventPipe(NULL),
	  fLock(NULL), fSema(MACH_PORT_NULL), fStatus(kIOReturnError),
	  fTransferred(0), fOpened(false)
{
}

HCIUSB::~HCIUSB()
{
	close();
}

bool HCIUSB::open(IOUSBHostDevice *device, IOService *owner)
{
	if (!device || !owner)
		return false;

	fLock = IOLockAlloc();
	if (!fLock) {
		QCA_LOG("IOLockAlloc failed");
		return false;
	}

	// 同步用的信号量。TODO: 换成 IOCommandGate + 异步回调
	if (semaphore_create(current_task(), &fSema, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) {
		QCA_LOG("semaphore_create failed");
		IOLockFree(fLock);
		fLock = NULL;
		return false;
	}

	fDevice = device;
	fDevice->retain();

	if (fDevice->open(owner) != kIOReturnSuccess) {
		QCA_LOG("open device failed");
		goto fail;
	}

	// 蓝牙 HCI 一般在 interface 0。TODO: 按实际描述符遍历
	fInterface = fDevice->copyInterface(0);
	if (!fInterface) {
		QCA_LOG("copyInterface(0) failed");
		goto fail;
	}

	if (fInterface->open(owner) != kIOReturnSuccess) {
		QCA_LOG("open interface failed");
		goto fail;
	}

	fEventPipe = findEventPipe();
	if (!fEventPipe) {
		QCA_LOG("no interrupt IN endpoint found");
		goto fail;
	}

	fOpened = true;
	QCA_LOG("transport ready");
	return true;

fail:
	close();
	return false;
}

void HCIUSB::close()
{
	// 注意：这里不 release fDevice，因为它是 provider，由 IOService 管理。
	if (fLock)
		IOLockLock(fLock);

	if (fEventPipe) {
		fEventPipe->release();
		fEventPipe = NULL;
	}
	if (fInterface) {
		fInterface->close(this);
		fInterface->release();
		fInterface = NULL;
	}
	if (fDevice) {
		fDevice->close(this);
		fDevice->release();
		fDevice = NULL;
	}
	fOpened = false;

	if (fLock)
		IOLockUnlock(fLock);

	if (fSema != MACH_PORT_NULL) {
		semaphore_destroy(current_task(), fSema);
		fSema = MACH_PORT_NULL;
	}
	if (fLock) {
		IOLockFree(fLock);
		fLock = NULL;
	}
}

IOUSBHostPipe *HCIUSB::findEventPipe()
{
	if (!fInterface)
		return NULL;

	const IOUSBInterfaceDescriptor *ifd = fInterface->getInterfaceDescriptor();
	if (!ifd)
		return NULL;

	for (uint8_t i = 0; i < ifd->bNumEndpoints; i++) {
		const IOUSBEndpointDescriptor *ep = fInterface->getEndpointDescriptor(i);
		if (!ep)
			continue;
		bool isInterrupt = (ep->bmAttributes & 0x03) == 0x03;
		bool isIN = (ep->bEndpointAddress & 0x80) != 0;
		if (isInterrupt && isIN) {
			QCA_LOG("event endpoint = 0x%02x", ep->bEndpointAddress);
			return fInterface->copyPipe(ep->bEndpointAddress);
		}
	}
	return NULL;
}

IOReturn HCIUSB::waitCompletion(uint32_t timeoutMs)
{
	mach_timespec_t ts;
	ts.tv_sec  = timeoutMs / 1000;
	ts.tv_nsec = (timeoutMs % 1000) * 1000000;

	kern_return_t kr = semaphore_timedwait(fSema, ts);
	if (kr == KERN_OPERATION_TIMED_OUT)
		return kIOReturnTimeout;
	if (kr != KERN_SUCCESS)
		return kIOReturnError;
	return fStatus;
}

void HCIUSB::controlComplete(void *owner, void *parameter,
                             IOReturn status, uint32_t actual)
{
	HCIUSB *self = (HCIUSB *)owner;
	self->fStatus = status;
	self->fTransferred = actual;
	semaphore_signal(self->fSema);
}

void HCIUSB::pipeComplete(void *owner, void *parameter,
                          IOReturn status, uint32_t actual)
{
	HCIUSB *self = (HCIUSB *)owner;
	self->fStatus = status;
	self->fTransferred = actual;
	semaphore_signal(self->fSema);
}

IOReturn HCIUSB::sendCommand(const void *packet, uint32_t length)
{
	if (!fOpened)
		return kIOReturnNotOpen;

	// btusb 就是这么发的：EP0 上的 class 请求，数据是 opcode+plen+params
	IOUSBDeviceRequest request;
	request.bmRequestType = 0x20;   // class | host->device | device
	request.bRequest      = 0x00;
	request.wValue        = 0;
	request.wIndex        = 0;
	request.wLength       = (uint16_t)length;

	IOMemoryDescriptor *md = IOMemoryDescriptor::withAddressRange(
		(mach_vm_address_t)packet, length, kIODirectionOut, NULL);
	if (!md)
		return kIOReturnNoMemory;

	IOUSBHostCompletion completion;
	completion.action    = &HCIUSB::controlComplete;
	completion.owner     = this;
	completion.parameter = NULL;

	IOLockLock(fLock);
	fStatus = kIOReturnError;
	fTransferred = 0;

	IOReturn ret = fDevice->deviceRequest(&request, md, &completion, 1000);
	if (ret == kIOReturnSuccess)
		ret = waitCompletion(1000);
	IOLockUnlock(fLock);

	md->release();

	if (ret != kIOReturnSuccess)
		QCA_LOG("control transfer failed 0x%x", ret);
	return ret;
}

IOReturn HCIUSB::readEvent(void *buffer, uint32_t capacity, uint32_t *transferred)
{
	if (!fOpened || !fEventPipe)
		return kIOReturnNotOpen;

	IOMemoryDescriptor *md = IOMemoryDescriptor::withAddressRange(
		(mach_vm_address_t)buffer, capacity, kIODirectionIn, NULL);
	if (!md)
		return kIOReturnNoMemory;

	IOUSBHostCompletion completion;
	completion.action    = &HCIUSB::pipeComplete;
	completion.owner     = this;
	completion.parameter = NULL;

	IOLockLock(fLock);
	fStatus = kIOReturnError;
	fTransferred = 0;

	IOReturn ret = fEventPipe->io(md, 1000, &completion);
	if (ret == kIOReturnSuccess)
		ret = waitCompletion(1000);
	uint32_t got = fTransferred;
	IOLockUnlock(fLock);

	md->release();

	if (ret == kIOReturnSuccess && transferred)
		*transferred = got;
	return ret;
}
