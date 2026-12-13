// SPDX-License-Identifier: ISC
/*
 * QCA9377 / QCA6174 register map.
 *
 * Values in this file were checked against Linux ath10k:
 *   drivers/net/wireless/ath/ath10k/hw.c     qca6174_regs
 *   drivers/net/wireless/ath/ath10k/hw.h
 *   drivers/net/wireless/ath/ath10k/targaddrs.h
 *
 * All offsets are BAR0 offsets. Do not add SOC_CORE_BASE twice.
 * QCA9377 uses qca6174_regs, not qca99x0_regs.
 */

#ifndef QCA9377_REGS_HPP
#define QCA9377_REGS_HPP

#include <IOKit/IOTypes.h>

// qca6174_regs
static const UInt32 kQCA9377RTCSOCBase       = 0x00000800;
static const UInt32 kQCA9377RTCWMACBase      = 0x00001000;
static const UInt32 kQCA9377SoCCoreBase      = 0x0003a000;
static const UInt32 kQCA9377CEWrapperBase    = 0x00034000;
static const UInt32 kQCA9377CE0Base          = 0x00034400;
static const UInt32 kQCA9377CEStride         = 0x00000400;
static const UInt32 kQCA9377PCIeLocalBase    = 0x00080000;

// SOC core registers
static const UInt32 kRegCoreCtrl             = 0x0000;
static const UInt32 kRegPCIeIntrEnable       = 0x0008;
static const UInt32 kRegPCIeIntrCause        = 0x000c;
static const UInt32 kRegCPUIntr              = 0x0010;
static const UInt32 kRegSOCChipID            = 0x00f0;
static const UInt32 kCoreCtrlCPUIntrMask     = 0x00002000;
static const UInt32 kPCIeIntrFirmwareMask    = 0x00000400;
static const UInt32 kPCIeIntrCEMaskAll       = 0x0007f800;

// QCA9377 firmware indicator is an absolute BAR0 address in ath10k.
static const UInt32 kQCA9377FWIndicator      = 0x0003a028;
static const UInt32 kFWIndEventPending       = 0x00000001;
static const UInt32 kFWIndInitialized        = 0x00000002;

// RTC SOC registers, relative to kQCA9377RTCSOCBase
static const UInt32 kRegSOCResetControl      = 0x0000;
static const UInt32 kRegSOCLFTimerControl0   = 0x0050;
static const UInt32 kSOCResetCEMask          = 0x00000001;
static const UInt32 kSOCResetCPUWarmMask     = 0x00000040;
static const UInt32 kSOCResetSI0Mask         = 0x00000000; // qca6174_regs
static const UInt32 kSOCLFTimerEnableMask    = 0x00000004;

// PCIe-local registers, relative to kQCA9377PCIeLocalBase
static const UInt32 kRegRTCState             = 0x0000;
static const UInt32 kRegPCIeSOCWake          = 0x0004;
static const UInt32 kRegSOCGlobalReset       = 0x0008;
static const UInt32 kRTCStateOn              = 3;
static const UInt32 kRTCStateMask            = 7;
static const UInt32 kPCIeSOCWakeMask         = 1;

// CE registers, relative to each CE's control address (qcax_ce_regs)
static const UInt32 kCESourceBase            = 0x0000;
static const UInt32 kCESourceSize            = 0x0004;
static const UInt32 kCEDestBase              = 0x0008;
static const UInt32 kCEDestSize              = 0x000c;
static const UInt32 kCECtrl1                 = 0x0010;
static const UInt32 kCEHostIE                = 0x002c;
static const UInt32 kCEHostWM                = 0x0030;
static const UInt32 kCEMiscIE                = 0x0034;
static const UInt32 kCESourceWriteIndex      = 0x003c;
static const UInt32 kCEDestWriteIndex        = 0x0040;
static const UInt32 kCECurrentSourceRead     = 0x0044;
static const UInt32 kCECurrentDestRead       = 0x0048;
static const UInt32 kCESourceWatermark       = 0x004c;
static const UInt32 kCEDestWatermark         = 0x0050;

// qcax_ctrl1 masks
static const UInt32 kCECtrl1DmaxMask         = 0x0000ffff;
static const UInt32 kCECtrl1SourceSwapMask   = 0x00010000;
static const UInt32 kCECtrl1DestSwapMask     = 0x00020000;
static const UInt32 kCEHostIECopyComplete    = 0x00000001;
static const UInt32 kCEHostWMMask            = 0x0000001e;
static const UInt32 kCEMiscErrorMask         = 0x000007e0;

// Shared target addresses
static const UInt32 kQCAHostInterestAddress  = 0x00400800;
static const UInt32 kQCAPatchLoadAddress     = 0x00001234;
static const UInt32 kQCA9377BoardDataSize    = 8192;
static const UInt32 kQCA9377IRAMBanks        = 9;

// host_interest member offsets
static const UInt32 kHIAppHostInterest       = 0x000;
static const UInt32 kHIOptionFlag            = 0x010;
static const UInt32 kHISerialEnable          = 0x014;
static const UInt32 kHISkipClockInit         = 0x020;
static const UInt32 kHIBE                    = 0x044;
static const UInt32 kHIBoardData             = 0x054;
static const UInt32 kHIBoardDataInitialized  = 0x058;
static const UInt32 kHIBoardExtData          = 0x0ac;
static const UInt32 kHIBoardExtDataConfig    = 0x0b0;
static const UInt32 kHIHCIPwrMgmtParamsExt   = 0x0bc;
static const UInt32 kHIOptionFlag2           = 0x0cc;
static const UInt32 kHIInterconnectState     = 0x0f8;
static const UInt32 kHIEarlyAlloc            = 0x100;
static const UInt32 kHIFWSwap                = 0x104;

static inline UInt32 QCAHostInterestItem(UInt32 offset)
{
	return kQCAHostInterestAddress + offset;
}

static inline UInt32 QCA9377CEBase(UInt32 ceID)
{
	return kQCA9377CE0Base + kQCA9377CEStride * ceID;
}

#endif
