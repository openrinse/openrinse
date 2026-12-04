cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
	set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(openrinse_stm32 C)

option(OPENRINSE_BRINGUP "Build the bring-up image (src/bringup.c) instead of src/core" OFF)
set(OPENRINSE_LINK_PORT TTL CACHE STRING "Link UART: TTL (USART2 PA14/PA15) or RS485 (USART1 PA9/PA10, DE PA12)")
set_property(CACHE OPENRINSE_LINK_PORT PROPERTY STRINGS TTL RS485)
set(OPENRINSE_LINK_BAUD 115200 CACHE STRING "Link baud rate")

if(OPENRINSE_LINK_PORT STREQUAL "TTL")
	set(LINK_RS485 0)
elseif(OPENRINSE_LINK_PORT STREQUAL "RS485")
	set(LINK_RS485 1)
else()
	message(FATAL_ERROR "OPENRINSE_LINK_PORT must be TTL or RS485")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/version.cmake)

set(COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../common")
set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/stm32f030r8.ld")

file(GLOB BOARD_SOURCES CONFIGURE_DEPENDS src/board/*.c)
file(GLOB LINK_SOURCES CONFIGURE_DEPENDS ${COMMON_DIR}/link/*.c)
if(OPENRINSE_BRINGUP)
	set(APP_SOURCES src/bringup.c)
	set(IMAGE openrinse-bringup)
else()
	file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/core/*.c)
	set(IMAGE openrinse)
endif()

set(BUILD_ID_DIR ${CMAKE_CURRENT_BINARY_DIR}/build_id)
add_custom_target(build_id
	COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${BUILD_ID_DIR}/build_id.h
		"-DSOURCES=${CMAKE_CURRENT_SOURCE_DIR}$<SEMICOLON>${COMMON_DIR}"
		-P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/build_id.cmake
	BYPRODUCTS ${BUILD_ID_DIR}/build_id.h
	VERBATIM)

add_executable(${IMAGE} src/main.c ${BOARD_SOURCES} ${APP_SOURCES} ${LINK_SOURCES})
set_target_properties(${IMAGE} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${LINKER_SCRIPT})
add_dependencies(${IMAGE} build_id)

target_include_directories(${IMAGE} PRIVATE src ${COMMON_DIR}/link ${BUILD_ID_DIR})
target_include_directories(${IMAGE} SYSTEM PRIVATE
	third_party/cmsis_core/Include
	third_party/cmsis_device_f0/Include)

target_compile_definitions(${IMAGE} PRIVATE STM32F030x8 OPENRINSE_LINK_BAUD=${OPENRINSE_LINK_BAUD}u
	OPENRINSE_LINK_RS485=${LINK_RS485} FW_VERSION_MAJOR=${OPENRINSE_VERSION_MAJOR}
	FW_VERSION_MINOR=${OPENRINSE_VERSION_MINOR}
	FW_VERSION_PATCH=${OPENRINSE_VERSION_PATCH})

set(CPU_FLAGS -mcpu=cortex-m0 -mthumb)

target_compile_options(${IMAGE} PRIVATE
	${CPU_FLAGS} -Os -g
	-Wall -Wextra -Werror
	-ffunction-sections -fdata-sections
	-fno-common)

target_link_options(${IMAGE} PRIVATE
	${CPU_FLAGS}
	-T${LINKER_SCRIPT}
	-nostartfiles
	--specs=nano.specs --specs=nosys.specs
	-Wl,--gc-sections
	-Wl,-Map=$<TARGET_FILE_DIR:${IMAGE}>/${IMAGE}.map,--cref
	-Wl,--print-memory-usage)

add_custom_command(TARGET ${IMAGE} POST_BUILD
	COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${IMAGE}> ${IMAGE}.bin
	COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/image_record.py ${IMAGE}.bin
		${IMAGE}.record
	COMMAND ${CMAKE_OBJCOPY} --update-section .image_record=${IMAGE}.record $<TARGET_FILE:${IMAGE}>
	COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:${IMAGE}> ${IMAGE}.hex
	COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${IMAGE}>
	WORKING_DIRECTORY $<TARGET_FILE_DIR:${IMAGE}>
	BYPRODUCTS ${IMAGE}.bin ${IMAGE}.hex ${IMAGE}.map ${IMAGE}.record
	VERBATIM)
