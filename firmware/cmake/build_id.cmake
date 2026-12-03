# Writes the build id header: cmake -DSRC_DIR=<dir in the repository> -DOUT=<header> [-DSOURCES=<dir>;<dir>] -P build_id.cmake
#
# Without SOURCES:
#   OPENRINSE_BUILD_ID: first 32 bits of the commit hash, 0 outside a git repository.
#   OPENRINSE_BUILD_DIRTY: 1 if files below firmware/ differ from the commit, or outside a git repository.
# With SOURCES (absolute directories):
#   OPENRINSE_BUILD_ID: first 32 bits of a SHA-1 over the git tree hashes of these directories, plus the diff against
#   the commit if they are dirty. Unchanged sources give the same id across commits and releases.
#   OPENRINSE_BUILD_DIRTY: 1 if tracked files below SOURCES differ from the commit, or outside a git repository.
# OUT is rewritten only when its content changes.

set(build_id 0)
set(build_dirty 1)

find_program(GIT git)
if(GIT)
	execute_process(COMMAND ${GIT} -C ${SRC_DIR} rev-parse HEAD
		OUTPUT_VARIABLE hash RESULT_VARIABLE res ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
	if(res EQUAL 0 AND hash MATCHES "^[0-9a-f]+$")
		if(SOURCES)
			set(scope ${SOURCES})
		else()
			set(scope ${CMAKE_CURRENT_LIST_DIR}/..)
		endif()
		execute_process(COMMAND ${GIT} -C ${SRC_DIR} status --porcelain --untracked-files=no -- ${scope}
			OUTPUT_VARIABLE changes RESULT_VARIABLE res ERROR_QUIET)
		if(res EQUAL 0 AND changes STREQUAL "")
			set(build_dirty 0)
		endif()

		if(SOURCES)
			execute_process(COMMAND ${GIT} -C ${SRC_DIR} rev-parse --show-toplevel
				OUTPUT_VARIABLE top RESULT_VARIABLE res ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
			set(content "")
			foreach(dir ${SOURCES})
				file(REAL_PATH ${dir} dir)
				file(RELATIVE_PATH rel ${top} ${dir})
				execute_process(COMMAND ${GIT} -C ${top} rev-parse HEAD:${rel}
					OUTPUT_VARIABLE tree RESULT_VARIABLE res ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
				if(NOT res EQUAL 0)
					message(FATAL_ERROR "build_id: ${rel} not in HEAD")
				endif()
				string(APPEND content "${rel} ${tree}\n")
			endforeach()
			if(build_dirty)
				execute_process(COMMAND ${GIT} -C ${top} diff --binary HEAD -- ${SOURCES}
					OUTPUT_VARIABLE diff ERROR_QUIET)
				string(APPEND content "${diff}")
			endif()
			string(SHA1 hash "${content}")
		endif()
		string(SUBSTRING ${hash} 0 8 build_id)
		set(build_id 0x${build_id})
	endif()
endif()

file(CONFIGURE OUTPUT ${OUT} CONTENT "#pragma once
#define OPENRINSE_BUILD_ID	${build_id}u
#define OPENRINSE_BUILD_DIRTY	${build_dirty}
")
