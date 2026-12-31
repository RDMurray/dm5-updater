cmake_minimum_required(VERSION 3.20)
project(dm5_threadx_os LANGUAGES C CXX ASM)

option(BUILD_HOST_TESTS "Build native host unit tests with ASan/UBSan" OFF)
set(BOARD "dm5" CACHE STRING "Target board: dm5 or ls100")

if(BUILD_HOST_TESTS)
    enable_testing()
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    add_executable(test_host_unit
        tests/test_host_unit.cpp
    )
    target_include_directories(test_host_unit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(test_host_unit PRIVATE /W4 /WX)
    else()
        target_compile_options(test_host_unit PRIVATE -Wall -Wextra -Werror -O1 -g)
    endif()
    add_test(NAME host_unit COMMAND test_host_unit)
    return()
endif()

if(NOT BOARD STREQUAL "dm5" AND NOT BOARD STREQUAL "ls100")
    message(FATAL_ERROR "BOARD must be 'dm5' or 'ls100', got '${BOARD}'")
endif()

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(TX_DIR   "${ROOT_DIR}/third_party/threadx")
set(TUSB_DIR "${ROOT_DIR}/third_party/tinyusb")

# ---------------------------------------------------------------------------
# Third-party: Eclipse ThreadX kernel + ARM11/GNU port (with VFPv2 overrides)
# ---------------------------------------------------------------------------
file(GLOB TX_COMMON_SRCS "${TX_DIR}/common/src/*.c")
set(TX_PORT_SRCS
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_context_save.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_fiq_context_restore.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_fiq_context_save.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_fiq_nesting_end.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_fiq_nesting_start.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_interrupt_control.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_interrupt_disable.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_interrupt_restore.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_irq_nesting_end.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_irq_nesting_start.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_thread_vectored_context_save.S"
    "${TX_DIR}/ports/arm11/gnu/src/tx_timer_interrupt.S"
    # VFPv2 + idle WFI overrides (keeps third_party/threadx submodule 100% clean)
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/tx_vfp/tx_thread_stack_build.S"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/tx_vfp/tx_thread_system_return.S"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/tx_vfp/tx_thread_context_restore.S"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/tx_vfp/tx_thread_schedule.S"
)

add_library(threadx STATIC ${TX_COMMON_SRCS} ${TX_PORT_SRCS})
target_include_directories(threadx PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176"
    "${TX_DIR}/common/inc"
    "${TX_DIR}/ports/arm11/gnu/inc"
)
target_compile_definitions(threadx PUBLIC TX_INCLUDE_USER_DEFINE_FILE)
target_compile_options(threadx PUBLIC $<$<COMPILE_LANGUAGE:C>:-Dasm=__asm__>)
target_compile_options(threadx PRIVATE -Wno-everything)

# ---------------------------------------------------------------------------
# Third-party: TinyUSB Device Stack (CDC-ACM, ThreadX OSAL)
# ---------------------------------------------------------------------------
set(TUSB_SRCS
    "${TUSB_DIR}/src/tusb.c"
    "${TUSB_DIR}/src/common/tusb_fifo.c"
    "${TUSB_DIR}/src/device/usbd.c"
    "${TUSB_DIR}/src/class/cdc/cdc_device.c"
)

add_library(tinyusb STATIC ${TUSB_SRCS})
target_include_directories(tinyusb PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/usb"
    "${TUSB_DIR}/src"
)
target_link_libraries(tinyusb PUBLIC threadx)
target_compile_options(tinyusb PRIVATE -Wno-everything)

# ---------------------------------------------------------------------------
# Project-owned firmware image (strict -Wall -Wextra -Werror)
# ---------------------------------------------------------------------------
if(BOARD STREQUAL "dm5")
    set(BOARD_SRC "boards/dm5/board_dm5.c")
    set(BOARD_DEF "BOARD_DM5=1")
else()
    set(BOARD_SRC "boards/ls100/board_ls100.c")
    set(BOARD_DEF "BOARD_LS100=1")
endif()

add_executable(threadx_os.elf
    arch/arm1176/vectors.S
    arch/arm1176/mmu_cache.c
    arch/arm1176/tx_port_glue.c
    arch/arm1176/aeabi_rt.c
    arch/arm1176/libc_min.c

    soc/em1d/aint.c
    soc/em1d/timer.c
    soc/em1d/smu_chg_gio.c
    soc/em1d/uart.c
    soc/em1d/spi.c
    soc/em1d/lcdc_imc.c
    soc/em1d/udc_nbu2ss.c

    ${BOARD_SRC}

    usb/dcd_em1d.c
    usb/usb_descriptors.c
    usb/usb_service.cpp

    core/console.cpp
    ui/fb_console.cpp
    shell/shell.cpp
    main.cpp
)

target_include_directories(threadx_os.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm1176"
    "${CMAKE_CURRENT_SOURCE_DIR}/soc/em1d"
    "${CMAKE_CURRENT_SOURCE_DIR}/boards"
    "${CMAKE_CURRENT_SOURCE_DIR}/usb"
    "${CMAKE_CURRENT_SOURCE_DIR}/core"
    "${CMAKE_CURRENT_SOURCE_DIR}/ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/shell"
)

target_compile_definitions(threadx_os.elf PRIVATE ${BOARD_DEF})
target_compile_options(threadx_os.elf PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Werror>
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Werror>
)

target_link_libraries(threadx_os.elf PRIVATE threadx tinyusb)
target_link_options(threadx_os.elf PRIVATE
    -nostdlib
    -fuse-ld=lld
    "-T${CMAKE_CURRENT_SOURCE_DIR}/linker/em1d_sdram.ld"
    "-Wl,--gc-sections"
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/threadx_os.map"
    "-Wl,--build-id=none"
)

# Emit raw binary image suitable for Dual-Boot Slot 2 packaging and QEMU -kernel
add_custom_command(TARGET threadx_os.elf POST_BUILD
    COMMAND "${ARM_OBJCOPY}" -O binary
            "$<TARGET_FILE:threadx_os.elf>"
            "${CMAKE_CURRENT_BINARY_DIR}/threadx_os.bin"
    COMMENT "Generating raw threadx_os.bin for ${BOARD}"
)
