# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# dmodem-ari: D-Modem's modem for Asterisk calls as an ARI application, a
# program of its own beside Asterisk (no module in it).  Its call is the
# PBX modules' (frontend/pbx/dmodem_bridge.c) on libdmodem.

add_executable(dmodem-ari dmodem_ari.cpp client.cpp json.cpp playout.cpp sip.cpp
	${DMODEM_PBX_DIR}/dmodem_bridge.c)
target_include_directories(dmodem-ari PRIVATE ${DMODEM_PBX_DIR}
	${PROJECT_SOURCE_DIR}/dsp)
target_compile_definitions(dmodem-ari PRIVATE _GNU_SOURCE)
target_compile_options(dmodem-ari PRIVATE -Wall)
find_package(Threads REQUIRED)
target_link_libraries(dmodem-ari PRIVATE dmodem Threads::Threads)

install(TARGETS dmodem-ari RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	COMPONENT dmodem-ari)

# dmodem-ari-diag: dmodem-ari with the live statistics of the debug line
# (docs/debug-line.md).  It runs beside dmodem-ari with its own ARI
# application (-a dmodem-diag).  It is not in "all":
#   cmake --build build --target dmodem-ari-diag
#   sudo cmake --install build --component dmodem-ari-diag
add_executable(dmodem-ari-diag EXCLUDE_FROM_ALL dmodem_ari.cpp client.cpp
	json.cpp playout.cpp sip.cpp ${DMODEM_PBX_DIR}/dmodem_bridge.c)
target_include_directories(dmodem-ari-diag PRIVATE ${DMODEM_PBX_DIR}
	${PROJECT_SOURCE_DIR}/dsp)
target_compile_definitions(dmodem-ari-diag PRIVATE _GNU_SOURCE)
target_compile_options(dmodem-ari-diag PRIVATE -Wall)
target_link_libraries(dmodem-ari-diag PRIVATE dmodem_diag Threads::Threads)
install(TARGETS dmodem-ari-diag RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	COMPONENT dmodem-ari-diag EXCLUDE_FROM_ALL OPTIONAL)

# the systemd unit (dmodem-ari.service.in), on Linux: in
# <prefix>/lib/systemd/system, a directory that systemd reads for
# /usr/local and /usr.  DMODEM_SYSTEMD_UNIT_DIR selects a different one.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(DMODEM_SYSTEMD_UNIT_DIR lib/systemd/system CACHE STRING
		"Where cmake --install puts dmodem-ari.service")
	configure_file(dmodem-ari.service.in dmodem-ari.service @ONLY)
	install(FILES ${CMAKE_CURRENT_BINARY_DIR}/dmodem-ari.service
		DESTINATION ${DMODEM_SYSTEMD_UNIT_DIR} COMPONENT dmodem-ari)
endif()

# the dmodem-ari component: dmodem-ari and its unit alone, not all of
# cmake --install:
#   cmake --build build --target dmodem-ari
#   sudo cmake --install build --component dmodem-ari

# playout_test: the playout by RTP timestamp (playout.cpp, issue #309)
# against a virtual RTP line with loss and reordering
if(DMODEM_TESTS)
	add_executable(ari_playout_test test/playout_test.cpp playout.cpp)
	target_include_directories(ari_playout_test PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR})
	dmodem_flags(ari_playout_test)
	dmodem_gtest(ari_playout_test LABELS quick)
endif()
