# Karabas-Pro bridge: RP2040 firmware (README.md). C11 on the pico-sdk, TinyUSB, Pico-PIO-USB.
#
#   cmake -S . -B build -G Ninja && ninja -C build      # build/karabas_pro_bridge.uf2
#
# The pico-sdk comes from PICO_SDK_PATH (the environment or -D) or is fetched at the pinned tag;
# Pico-PIO-USB is fetched at the pinned tag. The toolchain: arm-none-eabi gcc on PATH, or
# -DPICO_TOOLCHAIN_PATH=... (the earlephilhower one of PlatformIO works).
cmake_minimum_required(VERSION 3.13)

set(KPB_PICO_SDK_TAG 2.2.0)   # TinyUSB 0.18.0
set(KPB_PIO_USB_TAG 0.7.3)

if (NOT PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
  set(PICO_SDK_FETCH_FROM_GIT ON)
  set(PICO_SDK_FETCH_FROM_GIT_TAG ${KPB_PICO_SDK_TAG})
endif()

if (NOT PICO_PIO_USB_PATH)
  include(FetchContent)
  FetchContent_Declare(pico_pio_usb
    GIT_REPOSITORY https://github.com/sekigon-gonnoc/Pico-PIO-USB.git
    GIT_TAG ${KPB_PIO_USB_TAG}
    GIT_SHALLOW ON)
  FetchContent_Populate(pico_pio_usb)
  set(PICO_PIO_USB_PATH ${pico_pio_usb_SOURCE_DIR} CACHE PATH "Pico-PIO-USB sources")
endif()

set(PICO_BOARD pico)
include(cmake/pico_sdk_import.cmake)

project(karabas_pro_bridge C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(BUILD_VER "" CACHE STRING "firmware version")

add_executable(karabas_pro_bridge
  src/main.c
  src/usb_desc.c
  src/ps2dev.c
  src/blaster.c
  src/isp.c
)
target_include_directories(karabas_pro_bridge PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src)
target_compile_definitions(karabas_pro_bridge PRIVATE
  # the crystal of some boards starts slowly (as in karabas-go-firmware)
  PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64
)
if (BUILD_VER)
  target_compile_definitions(karabas_pro_bridge PRIVATE BUILD_VER="${BUILD_VER}")
endif()
target_compile_options(karabas_pro_bridge PRIVATE -Wall -O2)
target_link_libraries(karabas_pro_bridge PRIVATE
  pico_stdlib
  pico_multicore
  pico_unique_id
  hardware_adc
  hardware_uart
  tinyusb_device
  tinyusb_host
  tinyusb_pico_pio_usb
)
# all code in RAM: the bit-banged JTAG / ISP / PS/2 timing does not wait for the flash cache
pico_set_binary_type(karabas_pro_bridge copy_to_ram)
pico_add_extra_outputs(karabas_pro_bridge)
