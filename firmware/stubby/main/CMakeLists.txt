idf_component_register(SRCS "main.c" "display.c" "flash.c" "fonts.c" "ram_app.c" "stm.c"
		       PRIV_REQUIRES openrinse_board openrinse_link stm32_boot esp_driver_gpio esp_driver_spi
				     esp_driver_uart esp_lcd esp_mm esp_rom esp_timer spi_flash)

if(CMAKE_BUILD_EARLY_EXPANSION)
	return()
endif()

# ram_app.c: referenced only from IDF libraries linked after main
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_cache_get_alignment" "-u esp_cache_msync"
		      "-u spi_flash_cache_enabled")

set(BUILD_ID_DIR ${CMAKE_BINARY_DIR}/build_id)
add_custom_target(build_id
	COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_CURRENT_LIST_DIR} -DOUT=${BUILD_ID_DIR}/build_id.h
		-P ${CMAKE_CURRENT_LIST_DIR}/../../cmake/build_id.cmake
	BYPRODUCTS ${BUILD_ID_DIR}/build_id.h
	VERBATIM)
add_dependencies(${COMPONENT_LIB} build_id)
target_include_directories(${COMPONENT_LIB} PRIVATE ${BUILD_ID_DIR})
target_compile_definitions(${COMPONENT_LIB} PRIVATE OPENRINSE_VERSION="${OPENRINSE_VERSION}")
