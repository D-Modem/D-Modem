# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# codec_clearmode.so: RFC 4040's CLEARMODE for ISDN data calls over SIP,
# and with -DDMODEM_APP_DMODEM=ON app_dmodem.so, the DModem() dialplan
# application, built against the headers of an installed Asterisk (make
# install-headers, or the asterisk-dev package of a distribution); skipped
# when they are missing.
#
# app_dmodem.so has libdmodem (AGPL-3.0) inside a module of Asterisk
# (GPL-2.0-only), two licences that can't be combined: it is off by
# default, for building and running on your own Asterisk, and is not to be
# distributed.  dmodem-ari (../ari) is the Asterisk path to ship
# (LICENSING.md).
#
#   -DASTERISK_INCLUDE_DIR=...     headers elsewhere than the usual places
#   -DASTERISK_MODULES_DIR=...     where `cmake --install` puts the module
#   -DASTERISK_CONF_DIR=...        where the sample dmodem.conf goes

find_path(ASTERISK_INCLUDE_DIR asterisk.h
	PATHS /usr/include /usr/local/include)
if(NOT ASTERISK_INCLUDE_DIR OR
   NOT EXISTS ${ASTERISK_INCLUDE_DIR}/asterisk/module.h)
	message(STATUS "asterisk: Asterisk headers not found, skipped")
	return()
endif()
message(STATUS "asterisk: Asterisk headers in ${ASTERISK_INCLUDE_DIR}")

find_package(PkgConfig QUIET)
set(_modules_dir /usr/lib/asterisk/modules)
if(CMAKE_LIBRARY_ARCHITECTURE AND
   EXISTS /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/asterisk/modules)
	# Debian's and Ubuntu's packages
	set(_modules_dir /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/asterisk/modules)
endif()
if(PKG_CONFIG_FOUND)
	pkg_get_variable(_pc_modules asterisk modulesdir)
	if(_pc_modules)
		set(_modules_dir ${_pc_modules})
	endif()
endif()
set(ASTERISK_MODULES_DIR ${_modules_dir} CACHE PATH "Asterisk modules")
set(ASTERISK_CONF_DIR /etc/asterisk CACHE PATH "Asterisk configuration")

set(_dmodem_modules codec_clearmode)
if(DMODEM_APP_DMODEM)
	message(WARNING "app_dmodem: built for local use only; a built "
		"app_dmodem.so may not be distributed (LICENSING.md)")
	list(APPEND _dmodem_modules app_dmodem)
	add_library(app_dmodem MODULE app_dmodem.c ${DMODEM_PBX_DIR}/dmodem_bridge.c)
	set_target_properties(app_dmodem PROPERTIES PREFIX "")
	target_include_directories(app_dmodem PRIVATE ${ASTERISK_INCLUDE_DIR}
		${DMODEM_PBX_DIR})
	target_compile_definitions(app_dmodem PRIVATE _GNU_SOURCE
		AST_MODULE="app_dmodem"
		AST_MODULE_SELF_SYM=__internal_app_dmodem_self)
	target_compile_options(app_dmodem PRIVATE -Wall -g -O2 -pthread)
	# (Clang: Asterisk's utils.h declares RAII_VAR's cleanup with a block
	# type, Clang's stand-in for GCC's nested functions.  app_dmodem uses no
	# RAII_VAR, so no block is made and the module needs no BlocksRuntime)
	if(CMAKE_C_COMPILER_ID MATCHES "Clang")
		target_compile_options(app_dmodem PRIVATE -fblocks)
	endif()
	# the library's symbols stay inside the module
	target_link_libraries(app_dmodem PRIVATE dmodem)
	target_link_options(app_dmodem PRIVATE -Wl,--exclude-libs,ALL)

	# app_dmodem_diag.so: DModemDiag(), app_dmodem with the live
	# statistics of the debug line (docs/debug-line.md).  It loads
	# beside app_dmodem.so.  It is not in "all":
	#   cmake --build build --target app_dmodem_diag
	#   sudo cmake --install build --component app_dmodem_diag
	add_library(app_dmodem_diag MODULE EXCLUDE_FROM_ALL app_dmodem.c
		${DMODEM_PBX_DIR}/dmodem_bridge.c)
	set_target_properties(app_dmodem_diag PROPERTIES PREFIX "")
	target_include_directories(app_dmodem_diag PRIVATE
		${ASTERISK_INCLUDE_DIR} ${DMODEM_PBX_DIR})
	target_compile_definitions(app_dmodem_diag PRIVATE _GNU_SOURCE
		AST_MODULE="app_dmodem_diag"
		AST_MODULE_SELF_SYM=__internal_app_dmodem_diag_self)
	target_compile_options(app_dmodem_diag PRIVATE -Wall -g -O2 -pthread)
	if(CMAKE_C_COMPILER_ID MATCHES "Clang")
		target_compile_options(app_dmodem_diag PRIVATE -fblocks)
	endif()
	target_link_libraries(app_dmodem_diag PRIVATE dmodem_diag)
	target_link_options(app_dmodem_diag PRIVATE -Wl,--exclude-libs,ALL)
	install(TARGETS app_dmodem_diag LIBRARY
		DESTINATION ${ASTERISK_MODULES_DIR}
		COMPONENT app_dmodem_diag EXCLUDE_FROM_ALL OPTIONAL)
endif()

# the CLEARMODE pseudo-codec: a module of its own (nothing of D-Modem's,
# GPL-2.0-only like Asterisk), always built with the headers
add_library(codec_clearmode MODULE codec_clearmode.c)
set_target_properties(codec_clearmode PROPERTIES PREFIX "")
target_include_directories(codec_clearmode PRIVATE ${ASTERISK_INCLUDE_DIR})
target_compile_definitions(codec_clearmode PRIVATE _GNU_SOURCE
	AST_MODULE="codec_clearmode"
	AST_MODULE_SELF_SYM=__internal_codec_clearmode_self)
target_compile_options(codec_clearmode PRIVATE -Wall -g -O2 -pthread)
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
	target_compile_options(codec_clearmode PRIVATE -fblocks)
endif()

# the asterisk component: the modules that are built (OPTIONAL: after
# --target app_dmodem alone, codec_clearmode is not), and the sample
#   sudo cmake --install build --component asterisk
install(TARGETS ${_dmodem_modules}
	LIBRARY DESTINATION ${ASTERISK_MODULES_DIR} COMPONENT asterisk OPTIONAL)
install(FILES dmodem.conf.sample DESTINATION ${ASTERISK_CONF_DIR}
	COMPONENT asterisk)
