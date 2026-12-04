set(STM32_DIR ${CMAKE_CURRENT_LIST_DIR}/../../stm32)
set(OPENRINSE_STM32_IMAGE "${STM32_DIR}/build/openrinse.bin" CACHE FILEPATH "STM32 image embedded in the application")
set(STM32_IMAGE_COPY ${CMAKE_BINARY_DIR}/stm32_image.bin)
set(WEB_DIR ${CMAKE_CURRENT_LIST_DIR}/web)
set(WEB_GZ_DIR ${CMAKE_BINARY_DIR}/web)
set(WEB_PAGES index.html debug.html)

set(srcs "main.c" "api.c" "app.c" "auth.c" "cart.c" "commands.c" "ctrl.c" "cycles.c" "debug.c" "dns.c" "evlog.c"
	"link_master.c" "net.c" "portal.c" "pumps.c" "rtttl.c" "settings.c" "status.c" "mqtt.c" "mqtt_ha.c" "confirm.c" "stm32.c"
	"stm32_update.c" "strings.c" "ui.c" "ui/display.c" "ui/fonts/font_body.c" "ui/fonts/font_display.c"
	"ui/fonts/font_headline.c" "ui/fonts/font_hero.c" "ui/fonts/font_icon.c" "ui/fonts/font_label.c" "ui/fonts/font_small.c" "ui/fonts/font_title.c"
	"ui/input.c" "ui/layout.c" "ui/lights.c" "ui/scr_cassette.c" "ui/scr_confirm.c" "ui/scr_custom.c"
	"ui/scr_empty.c" "ui/scr_end.c" "ui/scr_fault.c" "ui/scr_idle.c" "ui/scr_link.c" "ui/scr_paused.c" "ui/scr_pump.c"
	"ui/scr_running.c" "ui/scr_settings.c" "ui/sound.c" "ui/wave.c" "update.c" "wallclock.c" "web.c" "wifi.c")

list(TRANSFORM WEB_PAGES APPEND .gz OUTPUT_VARIABLE web_gz)
list(TRANSFORM web_gz PREPEND ${WEB_GZ_DIR}/)

idf_component_register(SRCS ${srcs}
		       PRIV_REQUIRES openrinse_link openrinse_board stm32_boot esp_driver_uart esp_driver_gpio esp_driver_spi
				     esp_driver_ledc esp_driver_touch_sens esp_lcd esp_wifi esp_netif esp_event esp_http_server
				     esp_partition app_update bootloader_support esp_http_client nvs_flash esp_timer espcoredump
				     lwip spi_flash mbedtls
		       EMBED_FILES ${STM32_IMAGE_COPY} ${web_gz})

if(CMAKE_BUILD_EARLY_EXPANSION)
	return()
endif()

set(BUILD_ID_DIR ${CMAKE_BINARY_DIR}/build_id)
add_custom_target(build_id
	COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_CURRENT_LIST_DIR} -DOUT=${BUILD_ID_DIR}/build_id.h
		-P ${CMAKE_CURRENT_LIST_DIR}/../../cmake/build_id.cmake
	BYPRODUCTS ${BUILD_ID_DIR}/build_id.h
	VERBATIM)
add_dependencies(${COMPONENT_LIB} build_id)
# -iquote: strings.h on an -I path would shadow the C library <strings.h>
target_compile_options(${COMPONENT_LIB} PRIVATE -iquote ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(${COMPONENT_LIB} PRIVATE ${BUILD_ID_DIR})

if(EXISTS ${OPENRINSE_STM32_IMAGE})
	file(SIZE ${OPENRINSE_STM32_IMAGE} img_size)
	if(img_size EQUAL 0 OR img_size GREATER 65536)
		message(FATAL_ERROR "${OPENRINSE_STM32_IMAGE}: size ${img_size} B, expected 1..65536 B")
	endif()
	file(READ ${OPENRINSE_STM32_IMAGE} magic OFFSET 192 LIMIT 4 HEX)
	if(NOT magic STREQUAL "4f524952")
		message(FATAL_ERROR "${OPENRINSE_STM32_IMAGE}: no image record at offset 0xc0")
	endif()
	configure_file(${OPENRINSE_STM32_IMAGE} ${STM32_IMAGE_COPY} COPYONLY)
	message(STATUS "STM32 image ${OPENRINSE_STM32_IMAGE}: ${img_size} B")
elseif(OPENRINSE_STM32_IMAGE_REQUIRED)
	message(FATAL_ERROR "STM32 image ${OPENRINSE_STM32_IMAGE} not found")
else()
	file(WRITE ${STM32_IMAGE_COPY} "none")
	message(STATUS "STM32 image ${OPENRINSE_STM32_IMAGE} not found: STM32 updater disabled")
endif()

# Pages gzip-compressed at configure time; an edit re-runs the configure step. Python gzip with mtime 0:
# file(ARCHIVE_CREATE) writes the current time into the header, so the image would differ per build.
idf_build_get_property(python PYTHON)
foreach(page ${WEB_PAGES})
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${WEB_DIR}/${page})
	file(MAKE_DIRECTORY ${WEB_GZ_DIR})
	execute_process(COMMAND ${python} -c
		"import gzip, sys; open(sys.argv[2], 'wb').write(gzip.compress(open(sys.argv[1], 'rb').read(), 9, mtime=0))"
		${WEB_DIR}/${page} ${WEB_GZ_DIR}/${page}.gz
		COMMAND_ERROR_IS_FATAL ANY)
	file(SIZE ${WEB_GZ_DIR}/${page}.gz gz_size)
	message(STATUS "Web page ${page}: ${gz_size} B gzip")
endforeach()
