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

# bus_test: the media bus messages against the bytes of the specification
if(DMODEM_TESTS)
	add_executable(dpbx_bus_test test/bus_test.cpp bus.cpp)
	target_include_directories(dpbx_bus_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
	dmodem_flags(dpbx_bus_test)
	dmodem_gtest(dpbx_bus_test LABELS quick)
endif()
