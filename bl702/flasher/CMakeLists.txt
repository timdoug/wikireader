cmake_minimum_required(VERSION 3.15)

set(CONFIG_CHERRYUSB 1)
set(CONFIG_CHERRYUSB_DEVICE 1)
set(CONFIG_CHERRYUSB_DEVICE_CDC_ACM 1)

find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE})

# The USB device driver and CherryUSB configuration come from the patched
# bl616_dirtyjtag tree that fetch.sh lays out next to the SDK.
set(DIRTYJTAG $ENV{BL_SDK_BASE}/../bl616_dirtyjtag)
if(NOT EXISTS ${DIRTYJTAG}/src/bflb_usb_v1.c)
    message(FATAL_ERROR "${DIRTYJTAG} is missing; run bl702/fetch.sh")
endif()

sdk_add_include_directories(${DIRTYJTAG} src)
target_sources(app PRIVATE src/isp.c src/sha256.c src/usb_descriptors.c)

# The BL702 USB device driver with the fixes from bl616_dirtyjtag
get_target_property(lhal_sources liblhal SOURCES)
list(FILTER lhal_sources EXCLUDE REGEX "/bflb_usb_v1\\.c$")
set_property(TARGET liblhal PROPERTY SOURCES ${lhal_sources})
target_sources(app PRIVATE ${DIRTYJTAG}/src/bflb_usb_v1.c)

# Runs from RAM: the ROM loads it at 0x22010000
sdk_set_linker_script(${BL_SDK_BASE}/bsp/board/bl702dk/bl702_ram.ld)

sdk_set_main_file(src/main.c)
project(bl702_flasher)
