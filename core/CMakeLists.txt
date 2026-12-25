# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# The modem core (C++, namespace dcore): the AT command interpreter, the
# S-registers, the result codes, the call's state machine and its timers
# (dcore.h).  It runs the data pumps of ../dsp through their interface
# (interface.cpp) and the data link layer of ../link.
#
#   dmodem_core        object library
#   DMODEM_CORE_NEW_DIR, DMODEM_CORE_NEW_SRCS

set(DMODEM_CORE_NEW_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(_core modem.cpp at.cpp nvram.cpp config.cpp config_cli.cpp config_tui.cpp interface.cpp log.cpp homolog_data.cpp national.cpp q850.cpp quirks.cpp varcz.cpp v13.cpp v54.cpp v58.cpp v59.cpp)
list(TRANSFORM _core PREPEND ${DMODEM_CORE_NEW_DIR}/)
add_library(dmodem_core OBJECT ${_core})
target_include_directories(dmodem_core PUBLIC ${DMODEM_CORE_NEW_DIR}
	${DMODEM_DSP_DIR} ${DMODEM_LINK_DIR})
dmodem_flags(dmodem_core EXTRA)
set_target_properties(dmodem_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
# dmodem_core_diag: the same with DMODEM_DIAG, for the diagnostic
# targets of the debug line (docs/debug-line.md).  It is not in "all".
add_library(dmodem_core_diag OBJECT EXCLUDE_FROM_ALL ${_core})
target_include_directories(dmodem_core_diag PUBLIC ${DMODEM_CORE_NEW_DIR}
	${DMODEM_DSP_DIR} ${DMODEM_LINK_DIR})
target_compile_definitions(dmodem_core_diag PUBLIC DMODEM_DIAG=1)
dmodem_flags(dmodem_core_diag EXTRA)
set_target_properties(dmodem_core_diag PROPERTIES
	POSITION_INDEPENDENT_CODE ON)
set(DMODEM_CORE_NEW_DIR ${DMODEM_CORE_NEW_DIR} PARENT_SCOPE)
# the same as a source list (the 32 bit interop tests)
set(DMODEM_CORE_NEW_SRCS ${_core} PARENT_SCOPE)
