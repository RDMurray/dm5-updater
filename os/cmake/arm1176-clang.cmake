# CMake toolchain for ARM1176JZF-S (EMMA Mobile 1-D512) using LLVM Clang + LLD

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

# Try to find LLVM tools on PATH or in the standard Windows Swift toolchain directory.
find_program(ARM_CLANG clang
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin"
    REQUIRED)
find_program(ARM_CLANGXX clang++
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin"
    REQUIRED)
find_program(ARM_LLD ld.lld
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin"
    REQUIRED)
find_program(ARM_OBJCOPY llvm-objcopy
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin"
    REQUIRED)
find_program(ARM_SIZE llvm-size
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin")
find_program(ARM_AR llvm-ar
    HINTS "C:/Users/robbie/AppData/Local/Programs/Swift/Toolchains/6.3.2+Asserts/usr/bin")

set(CMAKE_C_COMPILER   "${ARM_CLANG}")
set(CMAKE_CXX_COMPILER "${ARM_CLANGXX}")
set(CMAKE_ASM_COMPILER "${ARM_CLANG}")
set(CMAKE_LINKER       "${ARM_LLD}")
if(ARM_AR)
    set(CMAKE_AR "${ARM_AR}")
endif()

# Never try to link host libraries during CMake compiler inspection.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(ARM1176_COMMON_FLAGS
    "--target=armv6k-none-eabi -mcpu=arm1176jzf-s -marm -mfpu=vfp -mfloat-abi=softfp -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -fno-common -fno-stack-protector")

set(CMAKE_C_FLAGS_INIT   "${ARM1176_COMMON_FLAGS} -std=c17 -O2 -g")
set(CMAKE_CXX_FLAGS_INIT "${ARM1176_COMMON_FLAGS} -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -O2 -g")
set(CMAKE_ASM_FLAGS_INIT "--target=armv6k-none-eabi -mcpu=arm1176jzf-s -marm -mfpu=vfp -mfloat-abi=softfp -g")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
