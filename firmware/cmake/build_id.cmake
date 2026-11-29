# Writes the build id header: cmake -DSRC_DIR=<dir in the repository> -DOUT=<header> -P build_id.cmake
#
# OPENRINSE_BUILD_ID: first 32 bits of the commit hash, 0 outside a git repository.
# OPENRINSE_BUILD_DIRTY: 1 if files below firmware/ differ from the commit, or outside a git repository.
# OUT is rewritten only when its content changes.

set(build_id 0)
set(build_dirty 1)

find_program(GIT git)
if(GIT)
	execute_process(COMMAND ${GIT} -C ${SRC_DIR} rev-parse HEAD
		OUTPUT_VARIABLE hash RESULT_VARIABLE res ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
	if(res EQUAL 0 AND hash MATCHES "^[0-9a-f]+$")
		string(SUBSTRING ${hash} 0 8 build_id)
		set(build_id 0x${build_id})
		execute_process(COMMAND ${GIT} -C ${SRC_DIR} status --porcelain --untracked-files=no -- ${CMAKE_CURRENT_LIST_DIR}/..
			OUTPUT_VARIABLE changes RESULT_VARIABLE res ERROR_QUIET)
		if(res EQUAL 0 AND changes STREQUAL "")
			set(build_dirty 0)
		endif()
	endif()
endif()

file(CONFIGURE OUTPUT ${OUT} CONTENT "#pragma once
#define OPENRINSE_BUILD_ID	${build_id}u
#define OPENRINSE_BUILD_DIRTY	${build_dirty}
")
