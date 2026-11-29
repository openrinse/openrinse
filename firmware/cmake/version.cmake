# Firmware version from firmware/VERSION (MAJOR.MINOR.PATCH, each 0..255: STM32 image record fields are 8 bit).
# Sets OPENRINSE_VERSION, OPENRINSE_VERSION_MAJOR, _MINOR, _PATCH; a change of VERSION reconfigures the project.

set(version_file ${CMAKE_CURRENT_LIST_DIR}/../VERSION)
file(STRINGS ${version_file} OPENRINSE_VERSION LIMIT_COUNT 1)
string(STRIP "${OPENRINSE_VERSION}" OPENRINSE_VERSION)
if(NOT OPENRINSE_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
	message(FATAL_ERROR "${version_file}: '${OPENRINSE_VERSION}' is not MAJOR.MINOR.PATCH")
endif()
set(OPENRINSE_VERSION_MAJOR ${CMAKE_MATCH_1})
set(OPENRINSE_VERSION_MINOR ${CMAKE_MATCH_2})
set(OPENRINSE_VERSION_PATCH ${CMAKE_MATCH_3})
foreach(v ${OPENRINSE_VERSION_MAJOR} ${OPENRINSE_VERSION_MINOR} ${OPENRINSE_VERSION_PATCH})
	if(v GREATER 255)
		message(FATAL_ERROR "${version_file}: version fields must be 0..255")
	endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${version_file})
