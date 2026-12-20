# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# optimize.cmake: link time optimisation (LTO) and profile guided
# optimisation (PGO) for every target that this project builds
# (docs/optimize.md).
#
#   DMODEM_LTO      on: the compiler optimises the whole program when it
#                   links (CMake's INTERPROCEDURAL_OPTIMIZATION).  The
#                   default is on with GCC in a Release or MinSizeRel
#                   build (17% less CPU time in dmodem_bench), and off
#                   in other builds: each test program's link then
#                   optimises the whole library again, which is slow.
#                   Off with Clang (no gain) and with other compilers,
#                   and in a cross build (the retro toolchains are not
#                   tested with it).
#   DMODEM_PGO      off (the default); generate: the programs write a
#                   profile when they stop; use: the compiler reads that
#                   profile.  GCC and Clang only.
#   DMODEM_PGO_DIR  the profile's directory (default: <build>/pgo)
#
# The target pgo-train (DMODEM_PGO=generate and DMODEM_TESTS) runs
# dmodem_bench on its training set and, with Clang, merges the profile
# into DMODEM_PGO_DIR/default.profdata.

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT CMAKE_CROSSCOMPILING AND
   CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel)$")
	set(_dmodem_lto_default ON)
else()
	set(_dmodem_lto_default OFF)
endif()
option(DMODEM_LTO "Link time optimisation (default: on with GCC, Release)"
	${_dmodem_lto_default})
set(DMODEM_PGO "off" CACHE STRING "Profile guided optimisation: off, generate or use")
set_property(CACHE DMODEM_PGO PROPERTY STRINGS off generate use)
set(DMODEM_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH
	"The directory of the PGO profile")

if(DMODEM_LTO)
	include(CheckIPOSupported)
	check_ipo_supported(RESULT _dmodem_ipo OUTPUT _dmodem_ipo_why
		LANGUAGES C CXX)
	if(_dmodem_ipo)
		set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
		message(STATUS "D-Modem: link time optimisation on")
	else()
		message(WARNING "D-Modem: no link time optimisation with this "
			"compiler: ${_dmodem_ipo_why}")
	endif()
endif()

set(_dmodem_pgo_ok "off;generate;use")
if(NOT DMODEM_PGO IN_LIST _dmodem_pgo_ok)
	message(FATAL_ERROR "DMODEM_PGO must be off, generate or use")
endif()
if(NOT DMODEM_PGO STREQUAL "off")
	if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		set(_dmodem_pgo_gen "-fprofile-generate=${DMODEM_PGO_DIR}"
			-fprofile-update=single)
		# (partial training: the code that the training did not
		# run stays optimised for speed, not for size)
		set(_dmodem_pgo_use "-fprofile-use=${DMODEM_PGO_DIR}"
			-fprofile-partial-training -Wno-missing-profile)
	elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
		set(_dmodem_pgo_gen
			"-fprofile-instr-generate=${DMODEM_PGO_DIR}/%m.profraw")
		set(_dmodem_pgo_use
			"-fprofile-instr-use=${DMODEM_PGO_DIR}/default.profdata"
			-Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
	else()
		message(FATAL_ERROR "DMODEM_PGO: GCC or Clang only")
	endif()
	if(DMODEM_PGO STREQUAL "generate")
		file(MAKE_DIRECTORY ${DMODEM_PGO_DIR})
		add_compile_options(${_dmodem_pgo_gen})
		add_link_options(${_dmodem_pgo_gen})
	else()
		add_compile_options(${_dmodem_pgo_use})
	endif()
	message(STATUS "D-Modem: PGO ${DMODEM_PGO} (${DMODEM_PGO_DIR})")
endif()

# dmodem_pgo_train(): the target pgo-train, after dsp/test has made
# dmodem_bench.  It runs the rate matrix and the V.ARC cases (the matrix
# has none), with another noise seed than the standard set's.
function(dmodem_pgo_train)
	if(NOT DMODEM_PGO STREQUAL "generate" OR NOT TARGET dmodem_bench)
		return()
	endif()
	# (sh: a case that does not get its data makes dmodem_bench stop
	# with 1, and the profile is good all the same)
	set(_bench $<TARGET_FILE:dmodem_bench>)
	set(_cmds
		COMMAND sh -c "\"${_bench}\" -M || true"
		COMMAND sh -c "\"${_bench}\" -s 30 -S 7 varc_g711 varc_dmt48 varc_qam48 varc_pcm48 || true")
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		string(REGEX MATCH "^[0-9]+" _major
			"${CMAKE_CXX_COMPILER_VERSION}")
		get_filename_component(_bin ${CMAKE_CXX_COMPILER} DIRECTORY)
		find_program(DMODEM_LLVM_PROFDATA
			NAMES "llvm-profdata-${_major}" llvm-profdata
			HINTS ${_bin})
		if(NOT DMODEM_LLVM_PROFDATA)
			message(FATAL_ERROR "DMODEM_PGO with Clang needs llvm-profdata")
		endif()
		list(APPEND _cmds COMMAND sh -c
			"${DMODEM_LLVM_PROFDATA} merge -o '${DMODEM_PGO_DIR}/default.profdata' '${DMODEM_PGO_DIR}'/*.profraw")
	endif()
	add_custom_target(pgo-train ${_cmds}
		DEPENDS dmodem_bench
		WORKING_DIRECTORY ${DMODEM_PGO_DIR}
		VERBATIM
		USES_TERMINAL
		COMMENT "PGO: dmodem_bench's training set")
endfunction()
