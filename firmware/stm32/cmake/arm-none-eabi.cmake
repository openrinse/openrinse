# Toolchain file for arm-none-eabi-gcc (Arm GNU Toolchain 14.2.rel1).
# ARM_TOOLCHAIN_DIR: toolchain root (contains bin/); empty = use arm-none-eabi-gcc from PATH.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT DEFINED ARM_TOOLCHAIN_DIR)
	set(ARM_TOOLCHAIN_DIR "$ENV{ARM_TOOLCHAIN_DIR}")
endif()
set(ARM_TOOLCHAIN_DIR "${ARM_TOOLCHAIN_DIR}" CACHE PATH "Arm GNU toolchain root")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARM_TOOLCHAIN_DIR)

if(ARM_TOOLCHAIN_DIR)
	set(_prefix "${ARM_TOOLCHAIN_DIR}/bin/arm-none-eabi-")
else()
	set(_prefix "arm-none-eabi-")
endif()

set(CMAKE_C_COMPILER   "${_prefix}gcc")
set(CMAKE_ASM_COMPILER "${_prefix}gcc")
set(CMAKE_OBJCOPY      "${_prefix}objcopy")
set(CMAKE_SIZE         "${_prefix}size")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
