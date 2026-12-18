cmake_minimum_required(VERSION 3.13)

if(NOT DEFINED PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
    set(PICO_SDK_PATH "D:/etc/pico/pico-sdk")
endif()
if(NOT DEFINED PICO_SDK_PATH)
    set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
endif()
include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")

project(rp1_fsto C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(rp1_fsto
    src/main.c src/usb_descriptors.c src/nor_protocol.c src/simple_nor_fs.c
    src/sched.c src/switch.S
)
target_include_directories(rp1_fsto PRIVATE src)
target_compile_definitions(rp1_fsto PRIVATE PICO_FLASH_SIZE_BYTES=8388608
    PICO_RP2040_USB_DEVICE_ENUMERATION_FIX=1
    PICO_TARGET_NAME="rp1_fsto")
target_link_options(rp1_fsto PRIVATE "-Wl,--defsym=__fs_partition_start=0x10080000"
    "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/src/flash_partition.ld")
set_property(TARGET rp1_fsto APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/flash_partition.ld")
target_link_libraries(rp1_fsto PRIVATE pico_stdlib hardware_flash pico_unique_id tinyusb_device)
pico_enable_stdio_uart(rp1_fsto 0)
pico_enable_stdio_usb(rp1_fsto 0)
pico_add_uf2_output(rp1_fsto)
