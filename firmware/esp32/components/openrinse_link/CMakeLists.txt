# Link codec shared with the STM32 firmware; the repository root must be visible to the build.
set(LINK_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../common/link)
idf_component_register(SRCS ${LINK_DIR}/link.c ${LINK_DIR}/link_msg.c
		       INCLUDE_DIRS ${LINK_DIR})
