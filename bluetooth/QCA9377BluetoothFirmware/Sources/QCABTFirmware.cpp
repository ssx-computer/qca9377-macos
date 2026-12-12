//
//  QCABTFirmware.cpp
//
//  所有标 [VERIFY] 的常量必须在移植时对照 Linux 源码确认：
//    drivers/bluetooth/btqca.h
//    drivers/bluetooth/btqca.c
//

#include "QCABTFirmware.hpp"
#include "FirmwareBlobs.hpp"

#include <string.h>

#define BT_LOG(fmt, ...) IOLog("QCA9377-BT: " fmt "\n", ##__VA_ARGS__)

// ---- HCI 标准 opcode ----
static const uint16_t kHCIOpReset            = 0x0C03;
static const uint16_t kHCIOpReadLocalVersion = 0x1001;

// ---- 厂商私有 opcode [VERIFY] ----
// 对照 btqca.h 里的 EDL_PATCH_CMD_OP / EDL_NVM_... 等定义
static const uint16_t kQCAOpPatchConfig = 0xFC00;	// [VERIFY]
static const uint16_t kQCAOpPatchData   = 0xFC01;	// [VERIFY]
static const uint16_t kQCAOpNVMConfig   = 0xFC02;	// [VERIFY]
static const uint16_t kQCAOpNVMData     = 0xFC03;	// [VERIFY]

// 单次传输上限 [VERIFY]
static const uint32_t kBlobChunkSize = 240;

// HCI 事件包类型
static const uint8_t kHCIEvtPacket = 0x04;
static const uint8_t kHCIEvtCommandComplete = 0x0E;

QCABTFirmware::QCABTFirmware() : fUSB(NULL), fSoc(kSocUnknown) {}
QCABTFirmware::~QCABTFirmware() {}

bool QCABTFirmware::attach(HCIUSB *usb)
{
	if (!usb)
		return false;
	fUSB = usb;
	return true;
}

// 发一条命令，等 Command Complete，返回 status 字节和参数长度。
bool QCABTFirmware::sendHCI(uint16_t opcode, const void *params, uint8_t plen,
                            uint8_t *outStatus, uint16_t *outLen)
{
	uint8_t cmd[3 + 255];
	cmd[0] = (uint8_t)(opcode & 0xFF);
	cmd[1] = (uint8_t)(opcode >> 8);
	cmd[2] = plen;
	if (plen && params)
		memcpy(cmd + 3, params, plen);

	IOReturn ret = fUSB->sendCommand(cmd, 3u + plen);
	if (ret != kIOReturnSuccess) {
		BT_LOG("send opcode 0x%04x failed 0x%x", opcode, ret);
		return false;
	}

	uint8_t evt[260];
	uint32_t got = 0;
	ret = fUSB->readEvent(evt, sizeof(evt), &got);
	if (ret != kIOReturnSuccess || got < 7) {
		BT_LOG("read event for 0x%04x failed (ret=0x%x got=%u)", opcode, ret, got);
		return false;
	}

	if (evt[0] != kHCIEvtPacket || evt[1] != kHCIEvtCommandComplete) {
		BT_LOG("unexpected event 0x%02x 0x%02x", evt[0], evt[1]);
		return false;
	}

	uint16_t evtOpcode = (uint16_t)evt[4] | ((uint16_t)evt[5] << 8);
	if (evtOpcode != opcode) {
		BT_LOG("event opcode mismatch: want 0x%04x got 0x%04x", opcode, evtOpcode);
		return false;
	}

	uint8_t status = evt[6];
	if (outStatus)
		*outStatus = status;
	if (outLen)
		*outLen = (uint16_t)(evt[2] - 3);	// 去掉 ncmd + opcode

	if (status != 0) {
		BT_LOG("command 0x%04x status 0x%02x", opcode, status);
		return false;
	}
	return true;
}

bool QCABTFirmware::readLocalVersion(Version *v)
{
	uint8_t status = 0;
	uint16_t len = 0;

	// 先 reset，保证状态机干净
	if (!sendHCI(kHCIOpReset, NULL, 0, &status, &len)) {
		BT_LOG("HCI Reset failed");
		return false;
	}

	// 再读版本。返回参数：status(1) hci_ver(1) hci_rev(2) lmp_ver(1)
	//                  manufacturer(2) lmp_sub(2)
	// 注意：sendHCI 的 outStatus 就是参数里的 status，这里需要原始参数，
	// 所以重新发一次并直接从事件里取。
	uint8_t cmd[3] = { (uint8_t)(kHCIOpReadLocalVersion & 0xFF),
	                   (uint8_t)(kHCIOpReadLocalVersion >> 8), 0 };
	if (fUSB->sendCommand(cmd, 3) != kIOReturnSuccess)
		return false;

	uint8_t evt[260];
	uint32_t got = 0;
	if (fUSB->readEvent(evt, sizeof(evt), &got) != kIOReturnSuccess || got < 15)
		return false;
	if (evt[0] != kHCIEvtPacket || evt[1] != kHCIEvtCommandComplete)
		return false;

	const uint8_t *p = evt + 6;	// status
	if (p[0] != 0) {
		BT_LOG("Read Local Version status 0x%02x", p[0]);
		return false;
	}

	v->hciVersion    = p[1];
	v->hciRevision   = (uint16_t)p[2] | ((uint16_t)p[3] << 8);
	v->lmpVersion    = p[4];
	v->manufacturer  = (uint16_t)p[5] | ((uint16_t)p[6] << 8);
	v->lmpSubversion = (uint16_t)p[7] | ((uint16_t)p[8] << 8);

	BT_LOG("version: hci=%u rev=0x%04x lmp=%u mfr=0x%04x sub=0x%04x",
	       v->hciVersion, v->hciRevision, v->lmpVersion,
	       v->manufacturer, v->lmpSubversion);
	return true;
}

bool QCABTFirmware::selectSoC(const Version &v)
{
	// [VERIFY] 对照 btqca.c 的 qca_get_soc_type()。
	// QCA9377 属于 Rome 3.2；具体靠 hciRevision / lmpSubversion 判别。
	if (v.manufacturer != 0x000F) {
		// 0x000F 是 Qualcomm 的 BT SIG company id [VERIFY]
		BT_LOG("manufacturer 0x%04x，不是预期的高通 ID", v.manufacturer);
	}
	fSoc = kSocRome32;
	return true;
}

bool QCABTFirmware::sendPatchConfig()
{
	// [VERIFY] struct qca_btsoc_version 的字段与字节序
	uint8_t cfg[2] = { 0x00, 0x00 };
	if (!sendHCI(kQCAOpPatchConfig, cfg, sizeof(cfg), NULL, NULL)) {
		BT_LOG("patch config failed");
		return false;
	}
	return true;
}

bool QCABTFirmware::sendNVMConfig()
{
	uint8_t cfg[2] = { 0x00, 0x00 };	// [VERIFY]
	if (!sendHCI(kQCAOpNVMConfig, cfg, sizeof(cfg), NULL, NULL)) {
		BT_LOG("nvm config failed");
		return false;
	}
	return true;
}

bool QCABTFirmware::downloadBlob(const char *name, const unsigned char *data, uint32_t len)
{
	if (!data || len == 0) {
		BT_LOG("%s: empty blob", name);
		return false;
	}

	BT_LOG("%s: uploading %u bytes", name, len);

	uint32_t sent = 0;
	while (sent < len) {
		uint32_t n = len - sent;
		if (n > kBlobChunkSize)
			n = kBlobChunkSize;

		// [VERIFY] patch 和 nvm 用的 opcode 可能不同
		uint16_t op = (strcmp(name, "nvm") == 0) ? kQCAOpNVMData : kQCAOpPatchData;

		if (!sendHCI(op, data + sent, (uint8_t)n, NULL, NULL)) {
			BT_LOG("%s: chunk at %u failed", name, sent);
			return false;
		}
		sent += n;
	}

	BT_LOG("%s: done", name);
	return true;
}

bool QCABTFirmware::upload()
{
	Version v = {};
	if (!readLocalVersion(&v))
		return false;
	if (!selectSoC(v))
		return false;

	if (!sendPatchConfig())
		return false;

	if (!downloadBlob("rampatch", qca_rampatch_usb_00000302,
	                  qca_rampatch_usb_00000302_len))
		return false;

	if (!sendNVMConfig())
		return false;

	if (!downloadBlob("nvm", qca_nvm_usb_00000302,
	                  qca_nvm_usb_00000302_len))
		return false;

	// 收尾 reset，让芯片进入正常工作模式
	uint8_t status = 0;
	uint16_t l = 0;
	if (!sendHCI(kHCIOpReset, NULL, 0, &status, &l)) {
		BT_LOG("final reset failed");
		return false;
	}

	BT_LOG("firmware upload complete");
	return true;
}
