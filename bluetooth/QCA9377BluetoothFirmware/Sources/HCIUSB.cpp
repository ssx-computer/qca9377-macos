//
//  HCIUSB.cpp
//

#include "HCIUSB.hpp"

#include <IOKit/IOMemoryDescriptor.h>

#define QCA_LOG(fmt, ...) IOLog("QCA9377-BT: " fmt "\n", ##__VA_ARGS__)

HCIUSB::HCIUSB()
	: fDevice(NULL), fInterface(NULL), fEventPipe(NULL),
	  fOwner(NULL), fOpened(false)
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

	fDevice = device;
	fOwner  = owner;
	fDevice->retain();

	if (!fDevice->open(owner)) {
		QCA_LOG("open device failed");
		goto fail;
	}

	fInterface = findInterface();
	if (!fInterface) {
		QCA_LOG("no IOUSBHostInterface child found");
		goto fail;
	}

	if (!fInterface->open(owner)) {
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
	if (fEventPipe) {
		fEventPipe->release();
		fEventPipe = NULL;
	}
	if (fInterface) {
		fInterface->close(fOwner);
		fInterface->release();
		fInterface = NULL;
	}
	if (fDevice) {
		fDevice->close(fOwner);
		fDevice->release();
		fDevice = NULL;
	}
	fOpened = false;
}

// IOUSBHost 里 interface 是 device 的子服务。某些情况下要等 setConfiguration
// 之后才会被创建，所以这里轮询一段时间。
IOUSBHostInterface *HCIUSB::findInterface()
{
	for (int attempt = 0; attempt < 20; attempt++) {
		OSIterator *iter = fDevice->getChildIterator(gIOServicePlane);
		if (iter) {
			OSObject *obj = NULL;
			while ((obj = iter->getNextObject()) != NULL) {
				IOUSBHostInterface *itf = OSDynamicCast(IOUSBHostInterface, obj);
				if (itf) {
					itf->retain();
					iter->release();
					return itf;
				}
			}
			iter->release();
		}

		if (attempt == 0) {
			const StandardUSB::ConfigurationDescriptor *cd =
				fDevice->getConfigurationDescriptor();
			if (cd)
				fDevice->setConfiguration(cd->bConfigurationValue, true);
		}

		IOSleep(50);
	}
	return NULL;
}

IOUSBHostPipe *HCIUSB::findEventPipe()
{
	const StandardUSB::InterfaceDescriptor *ifd = fInterface->getInterfaceDescriptor();
	const StandardUSB::ConfigurationDescriptor *cd = fInterface->getConfigurationDescriptor();
	if (!ifd || !cd)
		return NULL;

	const StandardUSB::Descriptor *cur = NULL;
	while ((cur = StandardUSB::getNextAssociatedDescriptorWithType(
	            cd, ifd, cur, StandardUSB::kDescriptorTypeEndpoint)) != NULL) {

		const StandardUSB::EndpointDescriptor *ed =
			(const StandardUSB::EndpointDescriptor *)cur;

		bool isInterrupt = (ed->bmAttributes & 0x03) == 0x03;
		bool isIN        = (ed->bEndpointAddress & 0x80) != 0;

		if (isInterrupt && isIN) {
			QCA_LOG("event endpoint = 0x%02x", ed->bEndpointAddress);
			return fInterface->copyPipe(ed->bEndpointAddress);
		}
	}
	return NULL;
}

IOReturn HCIUSB::sendCommand(const void *packet, uint32_t length)
{
	if (!fOpened)
		return kIOReturnNotOpen;

	// btusb 就是这么发的：EP0 上的 class 请求，数据是 opcode+plen+params
	StandardUSB::DeviceRequest request;
	request.bmRequestType = 0x20;   // class | host->device | device
	request.bRequest      = 0x00;
	request.wValue        = 0;
	request.wIndex        = 0;
	request.wLength       = (uint16_t)length;

	uint32_t transferred = 0;
	IOReturn ret = fDevice->deviceRequest(fOwner, request, (void *)packet,
	                                      transferred, 1000);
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

	uint32_t got = 0;
	IOReturn ret = fEventPipe->io(md, capacity, got, 1000);
	md->release();

	if (ret == kIOReturnSuccess && transferred)
		*transferred = got;
	return ret;
}
