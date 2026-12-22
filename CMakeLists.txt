# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# D-Modem: a software modem on SIP calls (dmodemd, with its SIP user
# agent built in), its modem core as a library (libdmodem) and the
# Asterisk module built on it.
#
#   cmake -B build && cmake --build build
#   ctest --test-dir build -L quick           the fast tests
#
# Options:
#   DMODEM_LIBRE       auto: an installed libre (pkg-config libre), else
#                      fetched; system: installed only; fetch: always
#                      build the pinned release
#   DMODEM_CRYPTO      the fetched libre's digests and AES (SRTP): mbedtls
#                      (Mbed TLS's crypto library, fetched and built with
#                      it, linked statically: the default), or openssl
#                      (the system's)
#   DMODEM_DMODEMD     build dmodemd (its SIP on libre)
#   DMODEM_EMBED       build libdmodem_embed: dmodemd as a library, for
#                      the desktop app (needs DMODEM_DMODEMD)
#   DMODEM_ASTERISK    build codec_clearmode when Asterisk's headers are found
#   DMODEM_APP_DMODEM  also build app_dmodem (off: libdmodem, AGPL, inside
#                      a GPLv2 Asterisk module; for your own Asterisk only,
#                      never to be distributed: see LICENSING.md)
#   DMODEM_TESTS       build the test programs and register them with ctest
#                      (with a 32 bit compiler also the interop tests
#                      against Smart Link's original DSP library)
#   DMODEM_USB         Windows and macOS: dmodemd's --usb (the SmartUSB56,
#                      the pico-serial Line and the Agere modem through
#                      libusb, fetched and built; before Vista through
#                      D-Modem's dmodem.sys, usb_win9x.cpp)
#   DMODEM_WERROR      warnings are errors (as in CI)
#   DMODEM_LTO         link time optimisation (default: on with GCC in a
#                      Release or MinSizeRel build)
#   DMODEM_PGO         profile guided optimisation: off, generate or use
#                      (cmake/optimize.cmake, docs/optimize.md)
#   DMODEM_PREFER_CLANG  Clang where it is installed, not GCC (a first
#                      configure without CC, CXX or a toolchain file)
cmake_minimum_required(VERSION 3.16)
# (cmake/rules.cmake: after CMake's settings for each compiler)
if(NOT CMAKE_USER_MAKE_RULES_OVERRIDE)
	set(CMAKE_USER_MAKE_RULES_OVERRIDE ${CMAKE_CURRENT_LIST_DIR}/cmake/rules.cmake)
endif()
# the compilers: Clang where it is installed (clang and clang++, else the
# newest clang-<n>), GCC otherwise.  Only when nothing else chose them:
# CC and CXX, -DCMAKE_C_COMPILER, a toolchain file (cross builds: their
# own, platforms/windows/mingw-w64.cmake takes Clang too), or an existing build
# directory's cache; and not on Windows hosts (MSVC's cl.exe)
option(DMODEM_PREFER_CLANG "Clang where it is installed, not GCC" ON)
if(DMODEM_PREFER_CLANG AND NOT CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_HOST_WIN32
   AND NOT CMAKE_C_COMPILER AND NOT CMAKE_CXX_COMPILER
   AND NOT DEFINED ENV{CC} AND NOT DEFINED ENV{CXX})
	foreach(_v "" -22 -21 -20 -19 -18 -17 -16 -15)
		find_program(_dmodem_clang clang${_v})
		find_program(_dmodem_clangxx clang++${_v})
		set(_c ${_dmodem_clang})
		set(_cxx ${_dmodem_clangxx})
		unset(_dmodem_clang CACHE)
		unset(_dmodem_clangxx CACHE)
		if(_c AND _cxx)
			set(CMAKE_C_COMPILER ${_c})
			set(CMAKE_CXX_COMPILER ${_cxx})
			break()
		endif()
	endforeach()
endif()
# macOS: 11 (Big Sur) and later, unless asked otherwise
include(${CMAKE_CURRENT_LIST_DIR}/platforms/macos/macos.cmake)
# MSVC: the static C runtime (/MT), here and in the projects built for
# it (libre, Mbed TLS): one dmodemd.exe, no vcruntime DLL beside it
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# (no build type given: MSVC's RelWithDebInfo below, not its Debug)
if(NOT DEFINED CMAKE_BUILD_TYPE)
	set(_dmodem_no_build_type TRUE)
endif()
project(dmodem VERSION 1.0.0 LANGUAGES C CXX)

# the version the modem gives (ATI, AT+GMR, dmodemd -v), in every program
# and test built here
add_compile_definitions("DMODEM_VERSION=\"${PROJECT_VERSION}\"")

# C++: the newest of C++26, C++23 and C++20 that CMake can ask this
# compiler for.  C++20 is the floor: the code uses no feature newer than
# C++20 that one of the CI compilers does not have.
set(CMAKE_CXX_STANDARD "")
foreach(_std 26 23 20)
	# (the option that CMake gives the compiler for it, if it knows
	# one; its list of compile features is not always complete)
	if(DEFINED CMAKE_CXX${_std}_STANDARD_COMPILE_OPTION)
		set(CMAKE_CXX_STANDARD ${_std})
		break()
	endif()
endforeach()
if(NOT CMAKE_CXX_STANDARD)
	message(FATAL_ERROR "dmodem needs a C++20 compiler "
		"(${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION})")
endif()
message(STATUS "C++${CMAKE_CXX_STANDARD}")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(DMODEM_LIBRE "auto" CACHE STRING "libre: auto, system or fetch")
set_property(CACHE DMODEM_LIBRE PROPERTY STRINGS auto system fetch)
# (Mbed TLS everywhere: libre needs a few digests and AES, not TLS, and
# only those parts of it are linked in; no OpenSSL to install or ship)
set(DMODEM_CRYPTO mbedtls CACHE STRING "libre's crypto: mbedtls or openssl")
set_property(CACHE DMODEM_CRYPTO PROPERTY STRINGS mbedtls openssl)
option(DMODEM_DMODEMD "Build dmodemd (SIP, needs libre)" ON)
# (the PBX parts are POSIX's alone: off on Windows unless asked for)
if(WIN32)
	set(_dmodem_pbx_default OFF)
else()
	set(_dmodem_pbx_default ON)
endif()
option(DMODEM_ASTERISK "Build codec_clearmode when Asterisk's headers are found"
	${_dmodem_pbx_default})
option(DMODEM_APP_DMODEM
	"Also build app_dmodem (local use only, not to be distributed: LICENSING.md)"
	OFF)
option(DMODEM_FREESWITCH "Build mod_dmodem when FreeSWITCH is found"
	${_dmodem_pbx_default})
option(DMODEM_ARI "Build dmodem-ari (D-Modem as an Asterisk ARI application)"
	${_dmodem_pbx_default})
option(DMODEM_DPBX "Build dmodem-dpbx (D-Modem as a worker of D-PBX)"
	${_dmodem_pbx_default})
option(DMODEM_TESTS "Build the test programs (ctest)" ON)
# (Windows and macOS: libusb is fetched and built for it,
# cmake/libusb.cmake; elsewhere the system's, pkg-config's libusb-1.0)
# (Windows before Vista, DMODEM_WINNT below 0x0600, the toolchain
# file's: libusb's Windows back ends need WinUSB or UsbDk, which 98 SE,
# ME, 2000 and XP do not have.  There dmodemd has libusb's calls on
# D-Modem's own driver instead, the windows-driver repository's
# dmodem.sys: frontend/dmodemd/usb_win9x.cpp, DMODEM_USB_WIN9X)
set(DMODEM_USB_WIN9X OFF)
if(WIN32 AND DMODEM_WINNT)
	math(EXPR _winnt "${DMODEM_WINNT}")
	if(_winnt LESS 1536)
		set(DMODEM_USB_WIN9X ON)
	endif()
endif()
# (Mac OS X before 10.4: libusb needs the IOKit USB interfaces of 10.4 and
# later, and the SDK of Mac OS X 10.0 has no IOKit headers)
set(_dmodem_usb_default ON)
if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET
		AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 10.4)
	set(_dmodem_usb_default OFF)
endif()
option(DMODEM_USB "dmodemd's --usb on Windows and macOS (libusb, fetched)"
	${_dmodem_usb_default})
option(DMODEM_WERROR "Treat compiler warnings as errors (CI)" OFF)

# the compilers' flags: GCC's and Clang's, or MSVC's (cl.exe, clang-cl).
# dmodem_flags(<target> [EXTRA] [NOOPT] [NODEBUG]) gives a target the
# warnings (-Wall, with -Wextra for EXTRA), and with GCC and Clang the
# debug information (-g) and optimisation (-O2) its own, whatever the
# build type; MSVC's come from the build type (RelWithDebInfo: Debug's
# unoptimised modem can't keep up).  DMODEM_LIBM is the maths library
# to link (none with MSVC).
if(MSVC)
	if(_dmodem_no_build_type AND NOT CMAKE_CONFIGURATION_TYPES)
		set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
			"Build type (Debug, Release, RelWithDebInfo)" FORCE)
	endif()
	set(DMODEM_LIBM "")
	# (the C library's POSIX names and its "unsafe" functions as they
	# are, sources as UTF-8, __cplusplus as the standard's, and the
	# conversion warnings GCC's -Wall doesn't give either)
	add_compile_definitions(_CRT_SECURE_NO_WARNINGS
		_CRT_NONSTDC_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
	add_compile_options(/utf-8
		$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
		/wd4244 /wd4267 /wd4305 /wd4146 /wd4018 /wd4996)
	# (cl.exe: the standard's preprocessor and rules, not its old ones;
	# clang-cl has them already)
	add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>
		$<$<CXX_COMPILER_ID:MSVC>:/permissive->)
	if(DMODEM_WERROR)
		add_compile_options(/WX)
	endif()
	# what of POSIX the C library lacks (platforms/windows/msvc/dmodem_msvc.h),
	# and unistd.h, strings.h, sys/time.h on it
	include_directories(BEFORE ${PROJECT_SOURCE_DIR}/platforms/windows/msvc)
	add_compile_options(/FI${PROJECT_SOURCE_DIR}/platforms/windows/msvc/dmodem_msvc.h)
else()
	set(DMODEM_LIBM m)
	# (Haiku: the sockets are libnetwork's, not the C library's)
	if(CMAKE_SYSTEM_NAME STREQUAL "Haiku")
		link_libraries(network)
	endif()
	if(DMODEM_WERROR)
		add_compile_options(-Werror)
	endif()
	# a * b + c rounded twice everywhere, never fused into one FMA: the
	# pumps' arithmetic then comes out the same on every architecture
	# (Clang fuses by default where the CPU has FMA, as on Apple
	# silicon and arm64 Linux; GCC outside ISO mode too), and with it
	# the tests' recorded transcripts (core_equiv)
	add_compile_options(-ffp-contract=off)
endif()
function(dmodem_flags target)
	cmake_parse_arguments(F "EXTRA;NOOPT;NODEBUG" "" "" ${ARGN})
	if(MSVC)
		target_compile_options(${target} PRIVATE /W3)
		return()
	endif()
	target_compile_options(${target} PRIVATE -Wall)
	if(F_EXTRA)
		target_compile_options(${target} PRIVATE -Wextra)
	endif()
	# (the classic Mac OS: no debug information. Clang cannot write
	# DWARF into XCOFF objects.)
	if(NOT F_NODEBUG AND NOT CMAKE_SYSTEM_NAME STREQUAL "MacOS9")
		target_compile_options(${target} PRIVATE -g)
	endif()
	if(NOT F_NOOPT)
		target_compile_options(${target} PRIVATE -O2)
	endif()
endfunction()

if(WIN32)
	# (M_PI and the like from math.h, which Windows' C library has
	# only on request) and no min/max macros from windows.h
	add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
	# the oldest Windows the programs run on: Windows 7 (0x0601), so
	# windows.h declares nothing newer.  win_imports.py (ctest
	# win7_imports) checks the programs' imports against it
	set(DMODEM_WINNT 0x0601 CACHE STRING
		"_WIN32_WINNT: the oldest Windows to run on (0x0601: Windows 7)")
	add_compile_definitions(_WIN32_WINNT=${DMODEM_WINNT}
		WINVER=${DMODEM_WINNT})
endif()
if(MINGW)
	# MinGW's own C99 printf and scanf: msvcrt's know no %zu or %lld.
	# (GCC checks format(printf) functions against msvcrt's printf
	# there all the same: the POSIX builds check the formats)
	add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
	add_compile_options(-Wno-format)
endif()

# Haiku: /boot/system is its packages' (read only); what isn't packaged
# goes in /boot/system/non-packaged, its data in data/, not share/
if(CMAKE_SYSTEM_NAME STREQUAL "Haiku")
	if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
		set(CMAKE_INSTALL_PREFIX "/boot/system/non-packaged" CACHE PATH
			"Install path prefix" FORCE)
	endif()
	set(CMAKE_INSTALL_DATAROOTDIR "data" CACHE PATH
		"read-only architecture-independent data root")
	# (and no sbin: the programs in bin, which is on the PATH)
	set(CMAKE_INSTALL_SBINDIR "bin" CACHE PATH "system admin executables")
endif()
include(GNUInstallDirs)
# (PROJECT_SOURCE_DIR: also as another project's subdirectory)
list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
# the threads: -pthread, or nothing where libc has them (Android)
find_package(Threads REQUIRED)

if(DMODEM_DMODEMD)
	include(libre)
endif()
if(DMODEM_TESTS)
	enable_testing()
	include(test_logs)
	include(gtest)
endif()
# LTO and PGO for every target below (cmake/optimize.cmake)
include(optimize)
# u8 .. s64 (include/dm_types.h), for every part of the tree
include_directories(${PROJECT_SOURCE_DIR}/include)

add_subdirectory(link)
add_subdirectory(dsp)
add_subdirectory(core)

# the programs and modules built on libdmodem are in frontend/, the
# support for one system alone in platforms/<system>/.  Each builds in
# build/<its name>: build/dmodemd/dmodemd, build/asterisk/... (docs/layout.md)
add_subdirectory(platforms/windows/winmodem winmodem)
add_subdirectory(frontend/dmodemd dmodemd)
# libdmodem_embed: dmodemd as a library (frontend/embed/dmodem_embed.h),
# for the desktop app (D-Modem/gui)
option(DMODEM_EMBED "Build libdmodem_embed (dmodemd as a library)" ON)
if(DMODEM_DMODEMD AND DMODEM_EMBED)
	add_subdirectory(frontend/embed embed)
endif()
# dmodem-capid: CAPI 2.0 on a D-Modem (POSIX)
if(NOT WIN32)
	add_subdirectory(frontend/capi capi)
endif()

# the PBX modules' call on libdmodem (frontend/pbx/dmodem_bridge.c),
# built into each
set(DMODEM_PBX_DIR ${PROJECT_SOURCE_DIR}/frontend/pbx)
if(DMODEM_ASTERISK)
	add_subdirectory(frontend/asterisk asterisk)
endif()
if(DMODEM_FREESWITCH)
	add_subdirectory(frontend/freeswitch freeswitch)
endif()
if(DMODEM_ARI)
	add_subdirectory(frontend/ari ari)
endif()
if(DMODEM_DPBX)
	add_subdirectory(frontend/dpbx dpbx)
endif()
# the FreePBX module (PHP): its package and its tests
add_subdirectory(frontend/freepbx freepbx)

if(DMODEM_TESTS)
	add_subdirectory(dsp/test)
	add_subdirectory(core/test)
	# pgo-train: DMODEM_PGO=generate's training run
	dmodem_pgo_train()

	# every function in the sources has a comment above it
	find_package(Python3 COMPONENTS Interpreter QUIET)
	if(Python3_Interpreter_FOUND)
		dmodem_add_test(doc_check ${Python3_EXECUTABLE}
			${PROJECT_SOURCE_DIR}/cmake/doc_check.py
			${PROJECT_SOURCE_DIR})
		set_tests_properties(doc_check PROPERTIES LABELS quick
			TIMEOUT 120)
		# the floating point types are f32 and f64 (dm_types.h),
		# not float and double (docs/floating-point.md)
		dmodem_add_test(float_check ${Python3_EXECUTABLE}
			${PROJECT_SOURCE_DIR}/cmake/float_check.py
			${PROJECT_SOURCE_DIR})
		set_tests_properties(float_check PROPERTIES LABELS quick
			TIMEOUT 120)
		# V.cvm's preset dictionary for V.44: the code's text is
		# the Recommendation's Annex E
		dmodem_add_test(v44_preset_check ${Python3_EXECUTABLE}
			${PROJECT_SOURCE_DIR}/cmake/v44_preset_check.py
			${PROJECT_SOURCE_DIR})
		set_tests_properties(v44_preset_check PROPERTIES LABELS quick
			TIMEOUT 60)
		# Windows: the programs and drivers load on Windows 7
		# (DMODEM_WINNT): no imports of Windows 8's or later
		if(WIN32)
			set(_win7)
			foreach(_t dmodemd dmodem-driver dmodemvm dmodemvm7)
				if(TARGET ${_t})
					get_target_property(_type ${_t} TYPE)
					if(_type MATCHES "EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY")
						list(APPEND _win7 $<TARGET_FILE:${_t}>)
					endif()
				endif()
			endforeach()
			if(_win7)
				dmodem_add_test(win7_imports ${Python3_EXECUTABLE}
					${PROJECT_SOURCE_DIR}/platforms/windows/win_imports.py
					${_win7})
				set_tests_properties(win7_imports PROPERTIES
					LABELS quick TIMEOUT 60)
			endif()
		endif()
	endif()
endif()
