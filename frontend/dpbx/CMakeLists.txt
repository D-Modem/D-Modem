# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# dmodem-dpbx: D-Modem as a worker of D-PBX, on its media bus
# (docs/dpbx.md).  Its call is the PBX modules' (frontend/pbx/dmodem_bridge.c)
# on libdmodem.

add_executable(dmodem-dpbx dmodem_dpbx.cpp bus.cpp ${DMODEM_PBX_DIR}/dmodem_bridge.c)
target_include_directories(dmodem-dpbx PRIVATE ${DMODEM_PBX_DIR})
target_compile_definitions(dmodem-dpbx PRIVATE _GNU_SOURCE)
target_compile_options(dmodem-dpbx PRIVATE -Wall)
find_package(Threads REQUIRED)
target_link_libraries(dmodem-dpbx PRIVATE dmodem Threads::Threads)

install(TARGETS dmodem-dpbx RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	COMPONENT dmodem-dpbx)

# dmodem-dpbx-diag: dmodem-dpbx with the live statistics of the debug
# line (docs/debug-line.md), for the application "diag".  It runs beside
# dmodem-dpbx on the same socket.  It is not in "all":
#   cmake --build build --target dmodem-dpbx-diag
#   sudo cmake --install build --component dmodem-dpbx-diag
add_executable(dmodem-dpbx-diag EXCLUDE_FROM_ALL dmodem_dpbx.cpp bus.cpp
	${DMODEM_PBX_DIR}/dmodem_bridge.c)
target_include_directories(dmodem-dpbx-diag PRIVATE ${DMODEM_PBX_DIR})
target_compile_definitions(dmodem-dpbx-diag PRIVATE _GNU_SOURCE)
target_compile_options(dmodem-dpbx-diag PRIVATE -Wall)
target_link_libraries(dmodem-dpbx-diag PRIVATE dmodem_diag Threads::Threads)
install(TARGETS dmodem-dpbx-diag RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	COMPONENT dmodem-dpbx-diag EXCLUDE_FROM_ALL OPTIONAL)

# bus_test: the media bus messages against the bytes of the specification
if(DMODEM_TESTS)
	add_executable(dpbx_bus_test test/bus_test.cpp bus.cpp)
	target_include_directories(dpbx_bus_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
	dmodem_flags(dpbx_bus_test)
	dmodem_gtest(dpbx_bus_test LABELS quick)

	# call_test: the test is the D-PBX core.  Modem and fax calls through
	# dmodem-dpbx, faster than real time; the diag call only when
	# dmodem-dpbx-diag is built (not in "all")
	add_executable(dpbx_call_test test/call_test.cpp bus.cpp
		${PROJECT_SOURCE_DIR}/dsp/test/fax_docs.cpp)
	target_include_directories(dpbx_call_test PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/dsp/test
		${DMODEM_DSP_DIR})
	target_compile_definitions(dpbx_call_test PRIVATE
		DPBX_WORKER="$<TARGET_FILE:dmodem-dpbx>"
		DPBX_WORKER_DIAG="$<TARGET_FILE:dmodem-dpbx-diag>")
	dmodem_flags(dpbx_call_test)
	target_link_libraries(dpbx_call_test PRIVATE dmodem GTest::gtest)
	add_dependencies(dpbx_call_test dmodem-dpbx)
	dmodem_gtest(dpbx_call_test LABELS quick)
endif()
