# ShelfKit hub on an RP2350 (CC2500 2.4 GHz hub + CC1101 sub-GHz sniffer), Pico SDK 2.x
#
#   cmake -S . -B build -G Ninja -DPICO_SDK_PATH=<sdk> -Dpicotool_DIR=<picotool>/picotool
#   ninja -C build
#
# or from the repo root: python ShelfKit-Firmware/tooling/build-all.py --targets rp2350-hub
# (finds the SDK in PICO_SDK_PATH or ~/.pico-sdk/sdk/<newest>, see tooling/README.md).
# Version stamp: -DSHELF_FW_MAJOR=1 -DSHELF_FW_MINOR=1 -DSHELF_FW_PATCH=0 -DSHELF_FW_BUILD=n
# Pin overrides: -DHUB_DEFINES="CC2500_CS=17;LED_PIN=-1" (see include/hub_config.h)

cmake_minimum_required(VERSION 3.13)

set(PICO_PLATFORM rp2350-arm-s CACHE STRING "")
set(PICO_BOARD pico2 CACHE STRING "")

include(pico_sdk_import.cmake)

project(shelfkit_rp2350_hub C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

set(COMMON ${CMAKE_CURRENT_LIST_DIR}/../../common/shelflink)

add_executable(shelfkit-rp2350-hub
    src/main.c
    src/cdc_io.c
    src/usb_descriptors.c
    src/ccx.c
    src/cc2500.c
    src/link.c
    src/hub.c
    src/sniff.c
    src/fwinfo.c
    ${COMMON}/sl_proto.c
)

target_include_directories(shelfkit-rp2350-hub PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${COMMON}
    ${COMMON}/inc
)

foreach(part SHELF_FW_MAJOR SHELF_FW_MINOR SHELF_FW_PATCH SHELF_FW_BUILD)
    if(DEFINED ${part})
        target_compile_definitions(shelfkit-rp2350-hub PRIVATE ${part}=${${part}})
    endif()
endforeach()
if(DEFINED HUB_DEFINES)
    target_compile_definitions(shelfkit-rp2350-hub PRIVATE ${HUB_DEFINES})
endif()

target_compile_options(shelfkit-rp2350-hub PRIVATE -Wall -Wextra -Wno-unused-parameter)
# the version stamp is never referenced from code: keep it through --gc-sections
target_link_options(shelfkit-rp2350-hub PRIVATE -Wl,--undefined=shelf_fw_info -Wl,--undefined=shelf_board_info)
target_compile_definitions(shelfkit-rp2350-hub PRIVATE SHELF_BOARD_ID=SHELF_BOARD_VOYAGER)

target_link_libraries(shelfkit-rp2350-hub
    pico_stdlib
    pico_unique_id
    pico_rand
    hardware_spi
    tinyusb_device
)

# printf goes to UART0 (GP0/GP1); USB belongs to the two hub ports
pico_enable_stdio_uart(shelfkit-rp2350-hub 1)
pico_enable_stdio_usb(shelfkit-rp2350-hub 0)

pico_add_extra_outputs(shelfkit-rp2350-hub)
