# QCA9377 macOS kext 构建
#
# 只在 macOS 上可用。参数按标准 kext 编译流程写，
# 但未经实机验证，第一次若链接失败请对照 Xcode 的 Kext 模板调整。

SDKROOT   ?= $(shell xcrun --show-sdk-path)
ARCH      ?= x86_64
# 目标系统。kext 链接后不含 LC_VERSION_MIN/LC_BUILD_VERSION，所以这不是"加载门槛"，
# 而是编译器可用性检查的下限：用了比它新的 API 会直接报错（-Werror=unguarded-availability）。
MINVER    ?= 13.0
BUILD     ?= build

KERNEL_HDR := $(SDKROOT)/System/Library/Frameworks/Kernel.framework/Headers

CXX      := xcrun clang++
CXXFLAGS := -arch $(ARCH) -mkernel -fapple-kext -std=c++17 \
            -mmacosx-version-min=$(MINVER) \
            -Wunguarded-availability -Werror=unguarded-availability \
            -nostdinc++ -fno-exceptions -fno-rtti -fno-builtin -fno-common \
            -fno-strict-aliasing -mno-red-zone -Oz \
            -DKERNEL -D__KERNEL__ -DPRIVATE \
            -isysroot $(SDKROOT) \
            -I$(KERNEL_HDR) \
            -Wno-unused-parameter -Wno-deprecated-declarations

LDFLAGS  := -arch $(ARCH) -nostdlib -Wl,-kext -Wl,-no_compact_unwind -bundle

# ---------------- bluetooth ----------------
BT_DIR   := bluetooth/QCA9377BluetoothFirmware
BT_NAME  := QCA9377BluetoothFirmware
BT_OUT   := $(BUILD)/$(BT_NAME).kext
BT_SRCS  := $(wildcard $(BT_DIR)/Sources/*.cpp)
BT_OBJS  := $(patsubst $(BT_DIR)/Sources/%.cpp,$(BUILD)/bt/%.o,$(BT_SRCS))

# ---------------- wifi ----------------
WF_DIR   := wifi/QCA9377PCIe
WF_NAME  := QCA9377PCIe
WF_OUT   := $(BUILD)/$(WF_NAME).kext
WF_SRCS  := $(wildcard $(WF_DIR)/Sources/*.cpp)
WF_OBJS  := $(patsubst $(WF_DIR)/Sources/%.cpp,$(BUILD)/wf/%.o,$(WF_SRCS))

.PHONY: all bt wifi clean check-sdk

all: bt wifi

check-sdk:
	@test -d "$(KERNEL_HDR)" || (echo "找不到 Kernel 头文件: $(KERNEL_HDR)"; exit 1)

$(BUILD)/bt/%.o: $(BT_DIR)/Sources/%.cpp check-sdk
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(BT_DIR)/Sources -c $< -o $@

$(BUILD)/wf/%.o: $(WF_DIR)/Sources/%.cpp check-sdk
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(WF_DIR)/Sources -c $< -o $@

bt: $(BT_OUT)
wifi: $(WF_OUT)

$(BT_OUT): $(BT_OBJS) $(BT_DIR)/Info.plist
	@mkdir -p $@/Contents/MacOS
	@cp $(BT_DIR)/Info.plist $@/Contents/Info.plist
	$(CXX) $(LDFLAGS) -o $@/Contents/MacOS/$(BT_NAME) $(BT_OBJS)
	@echo "built: $@"

$(WF_OUT): $(WF_OBJS) $(WF_DIR)/Info.plist
	@mkdir -p $@/Contents/MacOS
	@cp $(WF_DIR)/Info.plist $@/Contents/Info.plist
	$(CXX) $(LDFLAGS) -o $@/Contents/MacOS/$(WF_NAME) $(WF_OBJS)
	@echo "built: $@"

clean:
	rm -rf $(BUILD)
