SDK_DEMO_PATH ?= $(abspath .)
BL702_WORK ?= /tmp/bl702-fw
BL_SDK_BASE ?= $(BL702_WORK)/bouffalo_sdk
BUILD_DIR ?= $(BL702_WORK)/build/flasher
export BL_SDK_BASE
CHIP ?= bl702
BOARD ?= bl702dk
CROSS_COMPILE ?= riscv64-unknown-elf-
include $(BL_SDK_BASE)/project.build
