//
//  QCA9377Regs.hpp
//
//  QCA6174 家族（含 QCA9377）的寄存器偏移。
//
//  重要：不要直接把 BAR0 当平铺寄存器用。
//  ath10k 访问的是 SOC_CORE_BASE_ADDRESS | reg 这个窗口。
//  出处：drivers/net/wireless/ath/ath10k/pci.c、hw.h
//

#ifndef QCA9377_REGS_HPP
#define QCA9377_REGS_HPP

#include <IOKit/IOTypes.h>

// QCA6174/QCA9377 的 SoC core 窗口基址。
// [VERIFY] 在 hw.h 里找 SOC_CORE_BASE_ADDRESS
static const UInt32 kQCA9377SoCCoreBase = 0x00820000;

// 下面全部 [VERIFY]：对照 hw.h 里 QCA6174 hw_params 的
// target_reg_table / BMI 相关定义逐个填。
static const UInt32 kRegSOCID   = 0x0000;	// 芯片 ID
static const UInt32 kRegBMIBase = 0x0400;	// BMI 窗口起点
static const UInt32 kRegBMIArg  = 0x0404;
static const UInt32 kRegBMICmd  = 0x0408;
static const UInt32 kRegBMIRsp  = 0x040C;

// 第一次 bring-up 时 dump 多少字节，用来和 Linux 下对比
static const UInt32 kDumpLength = 0x40;

#endif
