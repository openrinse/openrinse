cmake_minimum_required(VERSION 3.20)
project(openrinse_stm32_test C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)
set(LINK ${CMAKE_CURRENT_SOURCE_DIR}/../../common/link)
set(ESP ${CMAKE_CURRENT_SOURCE_DIR}/../../esp32/main)

add_executable(core_test
	test_main.c
	test_util.c
	test_link.c
	test_cycle.c
	test_safety.c
	test_server.c
	test_mqtt_ha.c
	test_dnd.c
	sim_hw.c
	${LINK}/link.c
	${LINK}/link_msg.c
	${SRC}/core/core.c
	${SRC}/core/cycle.c
	${SRC}/core/evlog.c
	${SRC}/core/link_server.c
	${SRC}/core/ntc.c
	${SRC}/core/recipe.c
	${SRC}/core/safety.c
	${ESP}/cycles.c
	${ESP}/dnd.c
	${ESP}/mqtt_ha.c
)

target_include_directories(core_test PRIVATE ${SRC} ${SRC}/core ${LINK} ${ESP} ${CMAKE_CURRENT_SOURCE_DIR})
include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/version.cmake)
target_compile_definitions(core_test PRIVATE CORE_TEST FW_VERSION_MAJOR=${OPENRINSE_VERSION_MAJOR}
	FW_VERSION_MINOR=${OPENRINSE_VERSION_MINOR} FW_VERSION_PATCH=${OPENRINSE_VERSION_PATCH})
target_compile_options(core_test PRIVATE -Wall -Wextra -Werror -g -O1)
target_link_libraries(core_test PRIVATE m)

option(SANITIZE "Build with address and undefined behaviour sanitizers" ON)
if(SANITIZE)
	target_compile_options(core_test PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all
		-fno-omit-frame-pointer)
	target_link_options(core_test PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()
add_test(NAME core_test COMMAND core_test)
