# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# Test programs of the open data pumps, the library and the fax, and their
# ctest registrations.  Labels:
#   quick     offline, faster than real time (a few minutes in all)
#   spandsp   against spandsp's V.17 transmitter and T.4 encoder
#             (libspandsp-dev)
#   smartlink, agere, sm56, pctel, hsf, spanpeer   calls with the other
#             soft modems: Smart Link's (its original binary library),
#             the Agere, SM56, PCTel and HSF ones, spandsp's (needs -m32
#             on x86_64, Clang's or GCC's, and 32 bit libraries); long
#   open      calls between two open modems through the same driver
#   ring      netsim ringing the line, each country's way
#   adaptive  adaptive answer (+FAA=1): each modem's fax senders and data
#             callers into the open modem
#
#   ctest --test-dir build -L quick
set(S ${DMODEM_DSP_DIR})
set(_dsp ${DMODEM_DSP_SRCS})
# (dsp_util.cpp's loops: dsp_kernels.h's sets, with it in each list)
set(_kern ${S}/dsp_kernels.cpp ${S}/dsp_kernels_sse.cpp
	${S}/dsp_kernels_sse2.cpp ${S}/dsp_kernels_altivec.cpp)
# (and -maltivec for its AltiVec set with GCC on 32-bit PowerPC, as in
# dsp/CMakeLists.txt: a source's properties are those of its directory)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(powerpc|ppc)$")
	set_source_files_properties(${S}/dsp_kernels_altivec.cpp
		PROPERTIES COMPILE_OPTIONS "-maltivec;-mabi=altivec")
endif()
set(_fax ${S}/fax_modems.cpp ${S}/qam.cpp ${S}/qam_tables.cpp ${S}/dsp_util.cpp ${_kern}
	${S}/dp_fsk.cpp)

# every test source here on the same C library (libc_compat.h): Windows'
# setenv, unsetenv and mkdir's mode, and glibc's rand() where the C
# library isn't glibc (empty with glibc)
if(MSVC)
	add_compile_options(/FI${CMAKE_CURRENT_SOURCE_DIR}/libc_compat.h)
else()
	add_compile_options(-include ${CMAKE_CURRENT_SOURCE_DIR}/libc_compat.h)
endif()

function(dmodem_test_exe name)
	add_executable(${name} ${ARGN})
	target_include_directories(${name} PRIVATE ${S} ${DMODEM_LINK_DIR}
		${DMODEM_CORE_NEW_DIR})
	dmodem_flags(${name})
	target_link_libraries(${name} PRIVATE ${DMODEM_LIBM} Threads::Threads)
endfunction()

# netsim's NET_CODEC, codec_probe and the loopback's codec: AMR and AMR-WB, a mobile network's
# speech codecs on the line (libopencore-amrnb-dev, libopencore-amrwb-dev,
# libvo-amrwbenc-dev); without the libraries netsim says so
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(AMR QUIET opencore-amrnb opencore-amrwb vo-amrwbenc)
endif()

# the data pumps back to back: pump_test, and dsp_loopback to try a line
# from the command line (with a speech codec on it where the AMR libraries
# are: codec_sim)
add_library(dmodem_loopback OBJECT loopback.cpp test_util.cpp codec_sim.cpp)
target_include_directories(dmodem_loopback PRIVATE ${S})
dmodem_flags(dmodem_loopback)
if(AMR_FOUND)
	target_compile_definitions(dmodem_loopback PRIVATE DMODEM_HAVE_AMR)
	target_include_directories(dmodem_loopback PRIVATE ${AMR_INCLUDE_DIRS})
	target_link_libraries(dmodem_loopback PUBLIC ${AMR_LDFLAGS})
endif()
dmodem_test_exe(dsp_loopback dsp_loopback.cpp)
target_link_libraries(dsp_loopback PRIVATE dmodem_loopback dmodem_dsp)
dmodem_test_exe(pump_test pump_test.cpp)
target_link_libraries(pump_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(pump_test LABELS quick)
# the V.34, V.32 and V.61 pumps once more with no log: ctest gives the
# others DSP_DEBUG 5 (test_run.sh), and code that runs only in a log
# call's arguments is then not tested as the user has it
dmodem_add_test(pump_test_no_log $<TARGET_FILE:pump_test>
	--gtest_filter=*v34*:*v32*:*v61*)
set_tests_properties(pump_test_no_log PROPERTIES LABELS quick
	ENVIRONMENT DMODEM_TEST_DEBUG=0 TIMEOUT 300)
# the PCM encoders against unusable CPs (the core's calls and the log
# from dmodem_loopback)
dmodem_test_exe(pcm_cp_test pcm_cp_test.cpp)
target_link_libraries(pcm_cp_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(pcm_cp_test LABELS quick)

# the PCM upstream transmitter of the V.92 analogue modem: the reversals
# of Su in phase 3 (issue 265)
dmodem_test_exe(v92a_su_test v92a_su_test.cpp)
target_link_libraries(v92a_su_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(v92a_su_test LABELS quick)
# the prefilter design of the V.92 digital modem on simulated lines
# (issue 388): its CPU time and the fingerprints of its results
# (v92_pf_bench), and the design in parts against the design in one
# piece (v92_pf_test)
dmodem_test_exe(v92_pf_bench v92_pf_bench.cpp)
target_link_libraries(v92_pf_bench PRIVATE dmodem_loopback dmodem_dsp)
dmodem_test_exe(v92_pf_test v92_pf_test.cpp)
target_link_libraries(v92_pf_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(v92_pf_test LABELS quick)
# V.34 after V.8 agreed V.90: the digital modem's renegotiation is V.34's
dmodem_test_exe(v34_reneg_test v34_reneg_test.cpp)
target_link_libraries(v34_reneg_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(v34_reneg_test LABELS quick)
# phase 2 without the remote's L1 after our B-bar: a retrain, not a wait
dmodem_test_exe(v34_p2_l1_test v34_p2_l1_test.cpp)
target_link_libraries(v34_p2_l1_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(v34_p2_l1_test LABELS quick)
# V.34 half-duplex back to back: V.8 to the control channel, its data
# both ways, the primary channel's pages (its own core stubs)
dmodem_test_exe(v34_hdx_test v34_hdx_test.cpp test_util.cpp)
target_link_libraries(v34_hdx_test PRIVATE dmodem_dsp)
dmodem_gtest(v34_hdx_test LABELS quick)
# V.FC's data mode: its parameters, the Courier's points, encoder to decoder
dmodem_test_exe(vfc_test vfc_test.cpp test_util.cpp)
target_link_libraries(vfc_test PRIVATE dmodem_dsp)
dmodem_gtest(vfc_test LABELS quick)
# V.34's data transmitter: B1's ones before the link's bits
dmodem_test_exe(v34_b1_test v34_b1_test.cpp test_util.cpp)
target_link_libraries(v34_b1_test PRIVATE dmodem_dsp)
dmodem_gtest(v34_b1_test LABELS quick)
# dsp_util.cpp's tables: atan2 and the oscillators against the C library
dmodem_test_exe(dsp_math_test dsp_math_test.cpp)
target_link_libraries(dsp_math_test PRIVATE dmodem GTest::gtest)
dmodem_gtest(dsp_math_test LABELS quick)
# simd.h: each form of vec4 and vec2d against plain code on the FPU, and
# GoertzelBank against single filters, bit for bit: the form of the
# build (vector with GCC and Clang), the FPU arrays (scalar) and, on x86,
# the SSE intrinsics of Microsoft's compiler (intrin)
# (intrin: only where the target has SSE2, thus not win98's i486)
set(_simd_forms vector scalar)
include(CheckCXXSourceCompiles)
check_cxx_source_compiles("
#if !defined(__SSE2__) && !defined(_M_X64) && !(defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#error no SSE2
#endif
int main() { return 0; }" DMODEM_HAVE_SSE2)
if(DMODEM_HAVE_SSE2)
	list(APPEND _simd_forms intrin)
endif()
foreach(_form ${_simd_forms})
	dmodem_test_exe(simd_test_${_form} simd_test.cpp)
	target_link_libraries(simd_test_${_form} PRIVATE dmodem GTest::gtest)
	string(SUBSTRING ${_form} 0 1 _f0)
	string(TOUPPER ${_f0} _f0)
	string(SUBSTRING ${_form} 1 -1 _f1)
	target_compile_definitions(simd_test_${_form} PRIVATE
		SIMD_SUITE=Simd${_f0}${_f1})
	if(_form STREQUAL "scalar")
		target_compile_definitions(simd_test_${_form} PRIVATE
			DMODEM_SIMD_SCALAR)
	elseif(_form STREQUAL "intrin" AND NOT MSVC)
		target_compile_definitions(simd_test_${_form} PRIVATE
			DMODEM_SIMD_INTRIN)
	endif()
	dmodem_gtest(simd_test_${_form} LABELS quick)
endforeach()
# dsp_kernels.h: each set of instructions that the CPU has against the
# base set (a build with more than one set: 32-bit x86 without SSE2,
# PowerPC without AltiVec, or DMODEM_KERNEL_DISPATCH=1)
dmodem_test_exe(kernels_test kernels_test.cpp)
target_link_libraries(kernels_test PRIVATE dmodem GTest::gtest)
dmodem_gtest(kernels_test LABELS quick)
# bits.h: fields, the V.34 and frame CRCs, the HDLC FCS
dmodem_test_exe(bits_test bits_test.cpp)
dmodem_gtest(bits_test LABELS quick)
# g711.h: the laws' octets, reference values, sign and magnitude
dmodem_test_exe(g711_test g711_test.cpp)
dmodem_gtest(g711_test LABELS quick)
# +VSM's sample formats (voice_codec.h)
dmodem_test_exe(voice_codec_test voice_codec_test.cpp)
dmodem_gtest(voice_codec_test LABELS quick)
# dsp.h's DTMF detector on the generator's digits, G.711, twist, length
dmodem_test_exe(dtmf_test dtmf_test.cpp)
target_link_libraries(dtmf_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(dtmf_test LABELS quick)
# the call progress tones (ringing, busy) a voice dial listens for
dmodem_test_exe(call_tone_test call_tone_test.cpp)
target_link_libraries(call_tone_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(call_tone_test LABELS quick)
# the ring signal a modem codec hears on hook (an ALSA line's rings)
dmodem_test_exe(ring_detect_test ring_detect_test.cpp)
target_link_libraries(ring_detect_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(ring_detect_test LABELS quick)
# the countries' tones (../tones.cpp, netsim's NET_RING); the ringing through the
# ring detector to the core: a RING each ring, the auto answer
dmodem_test_exe(ring_tones_test ring_tones_test.cpp)
target_link_libraries(ring_tones_test PRIVATE dmodem_core dmodem_dsp dmodem_t30
	dmodem_link)
dmodem_gtest(ring_tones_test LABELS quick)
# the emulated hardware's mixins (hw/) on a host of the test's own
dmodem_test_exe(hw_test hw_test.cpp)
dmodem_gtest(hw_test LABELS quick)
# netsim's analogue impairments (line_impair.h) alone
dmodem_test_exe(line_impair_test line_impair_test.cpp)
dmodem_gtest(line_impair_test LABELS quick)
# (netsim: the interop calls' network, on POSIX's pipes and poll)
set(_amr_users codec_probe)
if(NOT WIN32)
	dmodem_test_exe(netsim netsim.cpp codec_sim.cpp test_util.cpp
		${S}/tones.cpp
		${S}/dsp_util.cpp ${_kern} ${S}/qam.cpp ${S}/v34_tables.cpp)
	# (line_flow.h)
	target_include_directories(netsim PRIVATE
		${PROJECT_SOURCE_DIR}/frontend/dmodemd)
	list(APPEND _amr_users netsim)
endif()
dmodem_test_exe(codec_probe codec_probe.cpp codec_sim.cpp)
if(AMR_FOUND)
	foreach(_t ${_amr_users})
		target_compile_definitions(${_t} PRIVATE DMODEM_HAVE_AMR)
		target_include_directories(${_t} PRIVATE ${AMR_INCLUDE_DIRS})
		target_link_libraries(${_t} PRIVATE ${AMR_LDFLAGS})
	endforeach()
	message(STATUS "tests: netsim with AMR and AMR-WB (NET_CODEC)")
else()
	message(STATUS "tests: AMR libraries not found, netsim without NET_CODEC")
endif()
# V.cvm's signal set back to back and through the codecs (codec_sim, where
# the AMR libraries are)
dmodem_test_exe(vcvm_test vcvm_test.cpp codec_sim.cpp ${S}/vcvm.cpp)
# its start-up: the capabilities, the messages and their message mode, the
# probing and the loading, and two DCEs' start-ups through the codecs
dmodem_test_exe(vcvm_startup_test vcvm_startup_test.cpp)
target_link_libraries(vcvm_startup_test PRIVATE dmodem_loopback dmodem_dsp)
# its data mode, and the Reed-Solomon code under it
dmodem_test_exe(vcvm_data_test vcvm_data_test.cpp)
target_link_libraries(vcvm_data_test PRIVATE dmodem_loopback dmodem_dsp)
# K56flex's data mode encoder and decoder
dmodem_test_exe(k56flex_test k56flex_test.cpp ${S}/k56flex.cpp
	${S}/k56flex_tables.cpp)
dmodem_gtest(k56flex_test LABELS quick)
dmodem_test_exe(x2_test x2_test.cpp ${S}/x2.cpp ${S}/x2_tables.cpp ${S}/k56flex.cpp
	${S}/k56flex_tables.cpp)
dmodem_gtest(x2_test LABELS quick)
# x2's client receiver on the server's training through a line
dmodem_test_exe(x2_rx_test x2_rx_test.cpp)
target_link_libraries(x2_rx_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(x2_rx_test LABELS quick)

dmodem_test_exe(x2s_test x2s_test.cpp)
target_link_libraries(x2s_test PRIVATE dmodem_loopback dmodem_dsp)
dmodem_gtest(x2s_test LABELS quick)

dmodem_test_exe(rs_test rs_test.cpp ${S}/rs.cpp)
dmodem_gtest(rs_test LABELS quick)
# V.ARC: the examples of its specification, the framing and link layers,
# V.ARC/G.711, V.ARC/DMT and the handshake back to back; the
# compression, with link/'s V.42bis and V.44
dmodem_test_exe(varc_test varc_test.cpp ${S}/varc.cpp ${S}/varc_dmt.cpp
	${S}/varc_locked.cpp ${S}/varc_sc.cpp ${S}/varc_pace.cpp ${_kern}
	${S}/varc_trellis.cpp ${S}/varc_ldpc.cpp ${S}/varc_hello.cpp ${S}/varc_lz.cpp
	${S}/varc_squeeze.cpp ${S}/varc_survey.cpp ${S}/varc_echo.cpp ${S}/vwb.cpp ${S}/rs.cpp
	${DMODEM_LINK_DIR}/v42bis.cpp ${DMODEM_LINK_DIR}/v44.cpp
	${DMODEM_CORE_NEW_DIR}/varcz.cpp)
dmodem_gtest(varc_test LABELS quick)
# jbig.h: T.82's coder test and artificial image (sequential and
# progressive), its tables, T.85's markers
dmodem_test_exe(jbig_test jbig_test.cpp ${S}/jbig.cpp ${S}/t4.cpp)
dmodem_gtest(jbig_test LABELS quick)
# jpeg.h: T.4 Annex E's JPEG, T.42's CIELAB
dmodem_test_exe(jpeg_test jpeg_test.cpp ${S}/jpeg.cpp)
dmodem_gtest(jpeg_test LABELS quick)
# t43.h: T.43's header, Gray code, image types; JBIG with more planes
dmodem_test_exe(t43_test t43_test.cpp ${S}/t43.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t4.cpp)
dmodem_gtest(t43_test LABELS quick)
# t44.h: T.44's mixed raster content, mode 1: stripes, layers, coders
dmodem_test_exe(t44_test t44_test.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t43.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t4.cpp)
dmodem_gtest(t44_test LABELS quick)
# jbig2.h: T.88 (JBIG2) coding
dmodem_test_exe(jbig2_test jbig2_test.cpp ${S}/jbig2.cpp ${S}/t45.cpp ${S}/t4.cpp)
dmodem_gtest(jbig2_test LABELS quick)
# the JBIG2 corpus (jbig2_corpus/): its streams made again, decoded, coded
# again with jbig2_recode() and compared with the files in the tree (the
# program includes jbig2.cpp)
dmodem_test_exe(jbig2_corpus jbig2_corpus.cpp ${S}/t45.cpp ${S}/t4.cpp)
if(DMODEM_TESTS_RUN)
	dmodem_add_test(jbig2_corpus $<TARGET_FILE:jbig2_corpus> --check
		${CMAKE_CURRENT_SOURCE_DIR}/jbig2_corpus)
	set_property(TEST jbig2_corpus APPEND PROPERTY LABELS quick)
endif()

# t45.h: T.45's run-length colour encoding
dmodem_test_exe(t45_test t45_test.cpp ${S}/t45.cpp)
dmodem_gtest(t45_test LABELS quick)
# t434.h: T.434's BINARY-DATA message in BER
dmodem_test_exe(t434_test t434_test.cpp ${S}/t434.cpp)
dmodem_gtest(t434_test LABELS quick)
# V.wb, the wideband mode: its parts, and caller and answerer on a
# simulated bare pair (vwb_line.cpp: cable, noise, interferers, the
# hybrid's echo, clocks apart, a dropout)
dmodem_test_exe(vwb_test vwb_test.cpp vwb_line.cpp ${S}/vwb.cpp ${S}/rs.cpp)
dmodem_gtest(vwb_test LABELS quick)
# and under libdmodem: AT&L1, V.42 and V.44 on top
# Telebit's PEP (pep.h): two of it back to back on a simple line
dmodem_test_exe(pep_test pep_test.cpp ${S}/pep.cpp ${S}/vwb.cpp ${S}/rs.cpp)
dmodem_gtest(pep_test LABELS quick)
dmodem_test_exe(vwb_call_test vwb_call_test.cpp vwb_line.cpp)
target_include_directories(vwb_call_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(vwb_call_test PRIVATE dmodem)
dmodem_gtest(vwb_call_test LABELS quick)
# V.ARC at wideband rates under libdmodem: AT&L1, no V.8, the handshake
# at the line's rate, then bulk data both ways
dmodem_test_exe(varc_wide_test varc_wide_test.cpp)
target_include_directories(varc_wide_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(varc_wide_test PRIVATE dmodem)
dmodem_gtest(varc_wide_test LABELS quick)
# leased lines and dry pairs in the voice band: AT&L1 and AT&L2, the
# 4-wire pumps, V.54's loops, V.13
dmodem_test_exe(leased_call_test leased_call_test.cpp)
target_include_directories(leased_call_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(leased_call_test PRIVATE dmodem)
dmodem_gtest(leased_call_test LABELS quick)
# the clear 64 kbit/s channel (AT+MS=CLEAR): two libdmodem modems on a
# simulated digital channel
dmodem_test_exe(clear_call_test clear_call_test.cpp)
target_include_directories(clear_call_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(clear_call_test PRIVATE dmodem)
dmodem_gtest(clear_call_test LABELS quick)
# V.110 against libosmocore's (OSMOCORE_SRC: a libosmocore source tree,
# 1.14 or later): its src/isdn/v110.c alone, built into this test, with
# the headers its build generates made here and talloc (which v110.c
# does not use) stubbed
set(OSMOCORE_SRC "" CACHE PATH "libosmocore's source tree, for v110_osmo_test")
if(OSMOCORE_SRC AND EXISTS ${OSMOCORE_SRC}/src/isdn/v110.c)
	set(_osmo_inc ${CMAKE_CURRENT_BINARY_DIR}/osmo_inc)
	file(READ ${OSMOCORE_SRC}/include/osmocom/core/bitXXgen.h.tpl _osmo_tpl)
	foreach(_n 16 32 64)
		string(REPLACE "XX" "${_n}" _osmo_h "${_osmo_tpl}")
		file(WRITE ${_osmo_inc}/osmocom/core/bit${_n}gen.h "${_osmo_h}")
	endforeach()
	file(WRITE ${_osmo_inc}/talloc.h
		"/* (talloc: not used by v110.c) */\n"
		"typedef void TALLOC_CTX;\n"
		"#define talloc_free(p) ((void)(p), 0)\n"
		"#define talloc_strdup(ctx, s) ((void)(ctx), (char *)(s))\n")
	add_library(osmo_v110_peer STATIC ${OSMOCORE_SRC}/src/isdn/v110.c
		osmo_v110_peer.c)
	target_include_directories(osmo_v110_peer PRIVATE ${_osmo_inc}
		${OSMOCORE_SRC}/include)
	set_target_properties(osmo_v110_peer PROPERTIES C_STANDARD 11
		C_EXTENSIONS ON)
	# (libosmocore's code, its warnings not ours)
	target_compile_options(osmo_v110_peer PRIVATE -w)
	dmodem_test_exe(v110_osmo_test v110_osmo_test.cpp)
	target_include_directories(v110_osmo_test PRIVATE
		${PROJECT_SOURCE_DIR}/frontend/dmodemd)
	target_link_libraries(v110_osmo_test PRIVATE dmodem osmo_v110_peer)
	dmodem_gtest(v110_osmo_test LABELS quick osmocom)
endif()
foreach(_t vcvm_test vcvm_startup_test vcvm_data_test)
	if(AMR_FOUND)
		target_compile_definitions(${_t} PRIVATE DMODEM_HAVE_AMR)
		target_include_directories(${_t} PRIVATE ${AMR_INCLUDE_DIRS})
		target_link_libraries(${_t} PRIVATE ${AMR_LDFLAGS})
	endif()
	dmodem_gtest(${_t} LABELS quick)
endforeach()
# the fax without a core: the modulations, T.4 and TIFF, two T.30 machines
# (libtiff's tiffcp, run by the test: not the build host's from a cross
# build's program)
if(CMAKE_CROSSCOMPILING)
	set(TIFFCP "")
else()
	find_program(TIFFCP tiffcp)
endif()
# (none found: "" for the test to skip, not TIFFCP-NOTFOUND)
set(_tiffcp "${TIFFCP}")
if(NOT TIFFCP)
	set(_tiffcp "")
endif()
dmodem_test_exe(fax_test fax_test.cpp fax_docs.cpp fax_stubs.cpp test_util.cpp ${S}/t30.cpp ${S}/fax_header.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp
	${S}/t4.cpp ${S}/tiff.cpp ${_fax})
target_compile_definitions(fax_test PRIVATE "TIFFCP=\"${_tiffcp}\"")
dmodem_gtest(fax_test LABELS quick)
# T.38: its packets, UDPTL, and two T.30 machines over it
dmodem_test_exe(t38_test t38_test.cpp fax_docs.cpp fax_stubs.cpp test_util.cpp
	${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp ${S}/t4.cpp ${S}/tiff.cpp ${_fax})
dmodem_gtest(t38_test LABELS quick)
# the T.38 gateway: our T.30 machine on audio through it to our T.30
# machine on T.38, each way
dmodem_test_exe(t38_gateway_test t38_gateway_test.cpp fax_docs.cpp fax_stubs.cpp test_util.cpp
	${S}/t38_gateway.cpp ${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp ${S}/t4.cpp ${S}/tiff.cpp ${_fax})
dmodem_gtest(t38_gateway_test LABELS quick)
# T.30 Annex F: two T.30 machines on V.34 half-duplex, and with one
# without it
dmodem_test_exe(t30_v34_test t30_v34_test.cpp fax_docs.cpp test_util.cpp
	${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp ${S}/t4.cpp ${S}/tiff.cpp)
target_link_libraries(t30_v34_test PRIVATE dmodem_dsp)
dmodem_gtest(t30_v34_test LABELS quick)
# class 1 over T.38: a DTE of its own through T.30 on the engine, our
# T.30 machine at the other end
dmodem_test_exe(class1_t38_test class1_t38_test.cpp fax_docs.cpp fax_stubs.cpp
	v34_hdx_stubs.cpp test_util.cpp ${S}/fax_class1.cpp ${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp ${S}/t4.cpp
	${S}/tiff.cpp ${_fax})
dmodem_gtest(class1_t38_test LABELS quick)
# class 1.0: a DTE of its own on V.34 half-duplex (T.31's V.34 data
# mode) against our T.30 machine on it, sending and receiving
dmodem_test_exe(class1_v34_test class1_v34_test.cpp fax_docs.cpp test_util.cpp
	${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp ${S}/t4.cpp ${S}/tiff.cpp)
target_link_libraries(class1_v34_test PRIVATE dmodem_dsp)
dmodem_gtest(class1_v34_test LABELS quick)
# fixed-line SMS's TPDUs: SMS-SUBMIT and SMS-DELIVER, the 7-bit
# alphabet and UCS2, against known encodings
dmodem_test_exe(sms_pdu_test sms_pdu_test.cpp ${S}/sms_pdu.cpp)
dmodem_gtest(sms_pdu_test LABELS quick)
# V.8 bis's messages, signals and their line coding
dmodem_test_exe(v8bis_test v8bis_test.cpp test_util.cpp fax_stubs.cpp
	${S}/v8bis.cpp ${S}/dsp_util.cpp ${_kern} ${S}/dp_fsk.cpp)
dmodem_gtest(v8bis_test LABELS quick)
# the test document for the Asterisk and FreeSWITCH fax scripts
dmodem_test_exe(fax_doc fax_doc.cpp fax_docs.cpp ${S}/t4.cpp ${S}/tiff.cpp)
target_link_libraries(fax_doc PRIVATE GTest::gtest)
# libdmodem: pairs of its modems back to back
dmodem_test_exe(dmodem_test dmodem_test.cpp
	${PROJECT_SOURCE_DIR}/frontend/dmodemd/rtp_events.cpp)
target_include_directories(dmodem_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(dmodem_test PRIVATE dmodem)
dmodem_gtest(dmodem_test LABELS quick)
# libdmodem as the far end of courier-emu's closed loop: the original
# USRobotics Courier firmware calls it (docs/dsp/x2-details.md); on
# POSIX's socketpair
if(NOT WIN32)
	dmodem_test_exe(courier_peer courier_peer.cpp)
	target_include_directories(courier_peer PRIVATE
		${PROJECT_SOURCE_DIR}/frontend/dmodemd)
	target_link_libraries(courier_peer PRIVATE dmodem)
endif()
# the PBX modules' call (frontend/pbx/dmodem_bridge.c): many callers at
# once on one server's unix socket
if(NOT WIN32)
	dmodem_test_exe(dmodem_bridge_test
		${PROJECT_SOURCE_DIR}/frontend/pbx/test/dmodem_bridge_test.cpp
		${PROJECT_SOURCE_DIR}/frontend/pbx/dmodem_bridge.c)
	target_include_directories(dmodem_bridge_test PRIVATE
		${PROJECT_SOURCE_DIR}/frontend/pbx
		${PROJECT_SOURCE_DIR}/frontend/dmodemd)
	target_compile_definitions(dmodem_bridge_test PRIVATE _GNU_SOURCE)
	target_link_libraries(dmodem_bridge_test PRIVATE dmodem)
	dmodem_gtest(dmodem_bridge_test LABELS quick TIMEOUT 300)
endif()
# a point of sale transaction (SDLC frames through V.80) over V.29
# FastPOS and V.22 fast connect
dmodem_test_exe(pos_test pos_test.cpp)
target_include_directories(pos_test PRIVATE ${PROJECT_SOURCE_DIR}/frontend/dmodemd)
target_link_libraries(pos_test PRIVATE dmodem)
dmodem_gtest(pos_test LABELS quick)
dmodem_test_exe(dmodem_fax_test dmodem_fax_test.cpp fax_docs.cpp)
target_link_libraries(dmodem_fax_test PRIVATE dmodem)
dmodem_gtest(dmodem_fax_test LABELS quick)
# the CPU benchmark of libdmodem: data calls back to back (V.92, V.90,
# V.91, V.34, V.32bis, V.22bis) and fax calls (V.17, V.29) for a fixed
# line time; the CPU time and a fingerprint of the output of each
# (docs/benchmark.md).  'cmake --build build --target bench' runs
# it; not a ctest test
dmodem_test_exe(dmodem_bench dmodem_bench.cpp fax_docs.cpp)
target_link_libraries(dmodem_bench PRIVATE dmodem GTest::gtest)
add_custom_target(bench
	COMMAND dmodem_bench -r 3
	DEPENDS dmodem_bench
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	USES_TERMINAL
	COMMENT "libdmodem CPU benchmark (fastest of 3 runs of each case)")

# --- spandsp: as Asterisk's SendFAX uses it (libspandsp-dev)
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(SPANDSP QUIET spandsp)
endif()
if(SPANDSP_FOUND)
	# its V.17 transmitter and T.4 encoder into our receivers; our T.30
	# against its (fax_state_t), both ways, with and without error
	# correction mode, ECM also with line hits
	dmodem_test_exe(spandsp_test spandsp_test.cpp spandsp_tx.cpp
		t30_spandsp.cpp t38_spandsp.cpp t38gw_spandsp.cpp ${S}/t38_gateway.cpp fax_docs.cpp fax_stubs.cpp test_util.cpp ${S}/t30.cpp ${S}/jbig.cpp ${S}/jpeg.cpp ${S}/t43.cpp ${S}/t44.cpp ${S}/t45.cpp ${S}/jbig2.cpp ${S}/t434.cpp ${S}/t38.cpp
		${S}/t4.cpp ${S}/tiff.cpp ${_fax})
	target_include_directories(spandsp_test PRIVATE ${SPANDSP_INCLUDE_DIRS})
	target_link_libraries(spandsp_test PRIVATE ${SPANDSP_LDFLAGS})
	dmodem_gtest(spandsp_test LABELS spandsp)
else()
	message(STATUS "tests: spandsp not found, its tests skipped")
endif()

# --- the interop calls: the open data pumps on the modem core
#     (half_open, half_open8 at 8000 Hz; 32 bit like the library) and
#     Smart Link's original library on the same core in their place
#     (half_smartlink), and the other modems below (classes on
#     modem_half.cpp), through interop_test.cpp (interop_call.cpp), with
#     netsim for the G.711 network.
#     The original library (smartlink/dsplibs.o, Smart Link's binary-only
#     DSP library) is a 32 bit i386 object: -m32 on x86_64.
set(DMODEM_M32 "")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
	set(DMODEM_M32 -m32)
endif()
# (our modem in the 32 bit programs, half_open and the like: its maths in
# SSE, as the 64 bit dmodemd's, not in x87's wider registers, whose
# rounding differs from compiler to compiler: Clang's and GCC's x87 code
# make different calls of it with a marginal peer)
set(DMODEM_M32_FP -msse2 -mfpmath=sse)
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${DMODEM_M32}")
set(CMAKE_REQUIRED_LINK_OPTIONS "${DMODEM_M32}")
check_cxx_source_compiles("int main() { return 0; }" DMODEM_HAVE_M32)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(WIN32)
	# (half modems on POSIX's ptys, pipes and processes)
	message(STATUS "tests: Windows, interop tests skipped")
	return()
endif()
if(NOT DMODEM_HAVE_M32 OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|i.86)$")
	message(STATUS "tests: no 32 bit i386 compiler, interop tests skipped")
	return()
endif()
foreach(_n half_open half_open8 half_smartlink)
	set(_rate 9600)
	set(_l "")
	if(_n STREQUAL "half_open8")
		set(_rate 8000)
	endif()
	if(_n STREQUAL "half_smartlink")
		# the library in place of the open data pumps; its runtime and
		# its V.92 pump come through smartlink_glue.cpp first (and
		# the ring detector of the line on hook, dsp_util.cpp's)
		set(_pumps smartlink_glue.cpp ${S}/dsp_util.cpp ${_kern} ${S}/tones.cpp
			${CMAKE_CURRENT_SOURCE_DIR}/smartlink/dsplibs.o)
		set(_l -no-pie -Wl,-z,noexecstack -Wl,--wrap=dp_runtime_create
			-Wl,--wrap=modem_dp_register)
	else()
		set(_pumps ${_dsp})
	endif()
	add_executable(${_n} half_open.cpp ${DMODEM_FRONT_SRCS}
		${DMODEM_CORE_NEW_SRCS} ${DMODEM_LINK_SRCS} ${_pumps})
	target_include_directories(${_n} PRIVATE ${DMODEM_FRONT_DIR} ${S}
		${DMODEM_LINK_DIR} ${DMODEM_CORE_NEW_DIR})
	target_compile_definitions(${_n} PRIVATE CONFIG_DEBUG_MODEM
		MODEM_RATE=${_rate})
	target_compile_options(${_n} PRIVATE ${DMODEM_M32} ${DMODEM_M32_FP}
		-w -g -O)
	target_link_options(${_n} PRIVATE ${DMODEM_M32} ${_l})
	target_link_libraries(${_n} PRIVATE ${DMODEM_LIBM} Threads::Threads)
endforeach()

# V.ARC against BinModem (docs/varc-spec.md): varc_binmodem.py puts
# half_open8 and binmodem-pipe back to back on a G.711 line, each way and
# in each law, in V.ARC/G.711, V.ARC/DMT and V.ARC/PCM locked.
# binmodem-pipe links BinModem (GPL-3.0) and is not part of D-Modem:
# give its path in DMODEM_BINMODEM_PIPE; without it the tests are
# skipped.
set(DMODEM_BINMODEM_PIPE "" CACHE FILEPATH
	"binmodem-pipe, for the V.ARC interop tests (optional)")
# V.ARC against BinModem on a sound card at 48000 Hz (varc_wide_test.cpp
# built with VARC_WIDE_BINMODEM): skipped without binmodem-pipe
if(NOT WIN32)
	dmodem_test_exe(varc_wide_binmodem_test varc_wide_test.cpp)
	target_compile_definitions(varc_wide_binmodem_test PRIVATE
		VARC_WIDE_BINMODEM)
	target_include_directories(varc_wide_binmodem_test PRIVATE
		${PROJECT_SOURCE_DIR}/frontend/dmodemd)
	target_link_libraries(varc_wide_binmodem_test PRIVATE dmodem)
	dmodem_gtest(varc_wide_binmodem_test LABELS binmodem TIMEOUT 120
		ENVIRONMENT "DMODEM_BINMODEM_PIPE=${DMODEM_BINMODEM_PIPE}")
endif()
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND DMODEM_TESTS_RUN)
	foreach(_law mu a)
		foreach(_dir answer call)
			set(_t varc_binmodem_${_law}law_${_dir})
			set(_x "")
			if(_dir STREQUAL "call")
				set(_x --dmodem-calls)
			endif()
			dmodem_add_test(${_t} ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
				--half $<TARGET_FILE:half_open8>
				"--binmodem=${DMODEM_BINMODEM_PIPE}"
				--law ${_law} ${_x}
				--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
			set_tests_properties(${_t} PROPERTIES LABELS binmodem
				SKIP_RETURN_CODE 77 TIMEOUT 120)
		endforeach()
	endforeach()
	# V.ARC/DMT: a 6 dB pad changes the codewords, so V.ARC/G.711
	# gives way to V.ARC/DMT (7.5); or BinModem says that its line is
	# not a G.711 call, so the handshake selects V.ARC/DMT
	foreach(_case "mu;pad;answer" "a;pad;call" "mu;wave;answer"
			"a;wave;call")
		list(GET _case 0 _law)
		list(GET _case 1 _how)
		list(GET _case 2 _dir)
		set(_t varc_binmodem_dmt_${_how}_${_law}law_${_dir})
		set(_x "")
		if(_dir STREQUAL "call")
			set(_x --dmodem-calls)
		endif()
		if(_how STREQUAL "pad")
			list(APPEND _x --pad 6)
		else()
			list(APPEND _x --line wave)
		endif()
		dmodem_add_test(${_t} ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
			--half $<TARGET_FILE:half_open8>
			"--binmodem=${DMODEM_BINMODEM_PIPE}"
			--law ${_law} ${_x} --seconds 90
			--expect-mode "V.ARC/DMT loaded"
			--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
		set_tests_properties(${_t} PROPERTIES LABELS binmodem
			SKIP_RETURN_CODE 77 TIMEOUT 300)
	endforeach()
	# V.ARC/QAM (+MS=VARCQ): BinModem measures the probe tones and
	# asks for a fit; V.ARC/PCM as a waveform: BinModem says that its
	# line is not a G.711 call, so the handshake does not lock it
	foreach(_case "q;codeword;mu;answer" "q;codeword;a;call"
			"p;wave;mu;call" "p;wave;a;answer")
		list(GET _case 0 _m)
		list(GET _case 1 _line)
		list(GET _case 2 _law)
		list(GET _case 3 _dir)
		if(_m STREQUAL "q")
			set(_t varc_binmodem_qam_${_law}law_${_dir})
			set(_mode "V.ARC/QAM loaded")
		else()
			set(_t varc_binmodem_pcmwave_${_law}law_${_dir})
			set(_mode "V.ARC/PCM loaded")
		endif()
		string(TOUPPER "VARC${_m}" _ms)
		set(_x "")
		if(_dir STREQUAL "call")
			set(_x --dmodem-calls)
		endif()
		dmodem_add_test(${_t} ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
			--half $<TARGET_FILE:half_open8>
			"--binmodem=${DMODEM_BINMODEM_PIPE}"
			--law ${_law} ${_x} --ms ${_ms} --line ${_line}
			--seconds 120 --expect-mode "${_mode}"
			--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
		set_tests_properties(${_t} PROPERTIES LABELS binmodem
			SKIP_RETURN_CODE 77 TIMEOUT 400)
	endforeach()
	# the compression of the stream (12): LZ as both ends have it by
	# default, V.44 and V.42bis when D-Modem allows only those
	foreach(_case "lz;mu;answer;;LZ" "lz;a;call;;LZ"
			"v44;mu;call;+VARCZ=1;V.44" "v42bis;a;answer;+VARCZ=1+DS44=0;V.42bis")
		list(GET _case 0 _z)
		list(GET _case 1 _law)
		list(GET _case 2 _dir)
		list(GET _case 3 _at)
		list(GET _case 4 _name)
		set(_t varc_binmodem_${_z}_${_law}law_${_dir})
		set(_x "")
		if(_dir STREQUAL "call")
			set(_x --dmodem-calls)
		endif()
		if(_at)
			list(APPEND _x --dm-at ${_at})
		endif()
		dmodem_add_test(${_t} ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
			--half $<TARGET_FILE:half_open8>
			"--binmodem=${DMODEM_BINMODEM_PIPE}"
			--law ${_law} ${_x}
			--expect-mode "compression ${_name} out, ${_name} in"
			--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
		set_tests_properties(${_t} PROPERTIES LABELS binmodem
			SKIP_RETURN_CODE 77 TIMEOUT 120)
	endforeach()
	# SLOWED and AGAIN (4.7) in V.ARC/QAM: a low-pass filter at 2 kHz
	# toward BinModem, which asks D-Modem to send slower; one at 1400 Hz
	# toward D-Modem, which asks BinModem; BinModem asks for a retrain
	dmodem_add_test(varc_binmodem_slowed_mulaw_call ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
		--half $<TARGET_FILE:half_open8>
		"--binmodem=${DMODEM_BINMODEM_PIPE}"
		--law mu --dmodem-calls --ms VARCQ --seconds 120
		--lowpass-to-bm 2000
		--expect-mode "the far end cannot hear this end: SLOWED 1"
		--log ${CMAKE_CURRENT_BINARY_DIR}/logs/varc_binmodem_slowed_mulaw_call.log)
	dmodem_add_test(varc_binmodem_slows_alaw_answer ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
		--half $<TARGET_FILE:half_open8>
		"--binmodem=${DMODEM_BINMODEM_PIPE}"
		--law a --ms VARCQ --seconds 150 --lowpass-to-dm 1400
		--expect-mode "nothing read of the far end: SLOWED 1"
		--log ${CMAKE_CURRENT_BINARY_DIR}/logs/varc_binmodem_slows_alaw_answer.log)
	dmodem_add_test(varc_binmodem_again_mulaw_answer ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
		--half $<TARGET_FILE:half_open8>
		"--binmodem=${DMODEM_BINMODEM_PIPE}"
		--law mu --ms VARCQ --seconds 120 --after 6
		--bm-retrain-after 2
		--expect-mode "trains again (the far end asked)"
		--log ${CMAKE_CURRENT_BINARY_DIR}/logs/varc_binmodem_again_mulaw_answer.log)
	set_tests_properties(varc_binmodem_slowed_mulaw_call
		varc_binmodem_slows_alaw_answer varc_binmodem_again_mulaw_answer
		PROPERTIES LABELS binmodem SKIP_RETURN_CODE 77 TIMEOUT 400)
	# V.8 bis first (+A8E, 3.4): D-Modem calls, BinModem's CL has the
	# V.ARC block and D-Modem's MS selects V.ARC; BinModem calls with
	# +VARCBIS and D-Modem has +MS=34 with +VARCBIS, and V.8 agrees on
	# V.ARC
	dmodem_add_test(varc_binmodem_v8bis_mulaw_call ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
		--half $<TARGET_FILE:half_open8>
		"--binmodem=${DMODEM_BINMODEM_PIPE}"
		--law mu --dmodem-calls --ms VARCQ
		--dm-at +A8E=1,1,,1 --bm-at +A8E=1,1,0,1
		--expect-mode "v8bis: CL: V.ARC at both ends"
		--expect-mode "V.ARC/QAM loaded"
		--log ${CMAKE_CURRENT_BINARY_DIR}/logs/varc_binmodem_v8bis_mulaw_call.log)
	dmodem_add_test(varc_binmodem_varcbis_alaw_answer ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
		--half $<TARGET_FILE:half_open8>
		"--binmodem=${DMODEM_BINMODEM_PIPE}"
		--law a --ms V34 --dm-ms 34
		--dm-at +A8E=1,1,,1+VARCBIS=2
		--bm-at +A8E=1,1,0,1 --bm-at +VARCBIS=2
		# BinModem measures the line for about 18 s here: the call is
		# loaded at 31 s, near the default end at 40 s
		--seconds 60
		--expect-mode "v8bis: MS: data"
		--expect-mode "V.8 agreed on V.ARC"
		--expect-mode "V.ARC/QAM loaded"
		--log ${CMAKE_CURRENT_BINARY_DIR}/logs/varc_binmodem_varcbis_alaw_answer.log)
	set_tests_properties(varc_binmodem_v8bis_mulaw_call
		varc_binmodem_varcbis_alaw_answer
		PROPERTIES LABELS binmodem SKIP_RETURN_CODE 77 TIMEOUT 120)
	# V.ARC/L16 (7.6): a line of 16-bit linear samples, each direction
	foreach(_dir answer call)
		set(_t varc_binmodem_l16_${_dir})
		set(_x "")
		if(_dir STREQUAL "call")
			set(_x --dmodem-calls)
		endif()
		dmodem_add_test(${_t} ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
			--half $<TARGET_FILE:half_open8>
			"--binmodem=${DMODEM_BINMODEM_PIPE}"
			--law l16 ${_x}
			--expect-mode "V.ARC/L16 loaded"
			--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
		set_tests_properties(${_t} PROPERTIES LABELS binmodem
			SKIP_RETURN_CODE 77 TIMEOUT 120)
	endforeach()
	# V.ARC/PCM locked to G.711 (+MS=VARCP at both ends)
	foreach(_law mu a)
		foreach(_dir answer call)
			set(_t varc_binmodem_pcm_${_law}law_${_dir})
			set(_x "")
			if(_dir STREQUAL "call")
				set(_x --dmodem-calls)
			endif()
			dmodem_add_test(${_t} ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/varc_binmodem.py
				--half $<TARGET_FILE:half_open8>
				"--binmodem=${DMODEM_BINMODEM_PIPE}"
				--law ${_law} ${_x} --ms VARCP
				--expect-mode "V.ARC/PCM locked loaded"
				--log ${CMAKE_CURRENT_BINARY_DIR}/logs/${_t}.log)
			set_tests_properties(${_t} PROPERTIES LABELS binmodem
				SKIP_RETURN_CODE 77 TIMEOUT 120)
		endforeach()
	endforeach()
endif()

# the open modem on an emulated HD-audio modem codec (half_hda.cpp): an
# Intel HD Audio controller (hw/hda.hpp) and a Silicon Labs Si3054
# (hw/si3054_hda.hpp), driven as Linux's snd-hda-codec-si3054 drives it
add_executable(half_hda half_hda.cpp modem_half.cpp ${DMODEM_FRONT_SRCS}
	${DMODEM_CORE_NEW_SRCS} ${DMODEM_LINK_SRCS} ${_dsp})
target_include_directories(half_hda PRIVATE ${DMODEM_FRONT_DIR} ${S}
	${DMODEM_LINK_DIR} ${DMODEM_CORE_NEW_DIR})
target_compile_definitions(half_hda PRIVATE CONFIG_DEBUG_MODEM)
target_compile_options(half_hda PRIVATE ${DMODEM_M32} ${DMODEM_M32_FP} -g -O)
target_link_options(half_hda PRIVATE ${DMODEM_M32})
target_link_libraries(half_hda PRIVATE ${DMODEM_LIBM} Threads::Threads)

# the peers' harnesses (modem_half.cpp) read their line as PipeModem does
# (line_frames.h)
set_source_files_properties(modem_half.cpp PROPERTIES INCLUDE_DIRECTORIES
	${DMODEM_FRONT_DIR})

# the Agere Systems soft modem as another peer (half_agere.cpp): its library,
# agrsm_core.o of agrsm-20070804 (Agere SoftModem 2.1.40; docs/interop.md)
set(DMODEM_AGERE_LIB "${CMAKE_CURRENT_SOURCE_DIR}/agere/agrsm_core.o" CACHE
	FILEPATH "agrsm_core.o of the Agere soft modem (interop tests)")
if(EXISTS "${DMODEM_AGERE_LIB}")
	add_executable(half_agere half_agere.cpp modem_half.cpp ${DMODEM_AGERE_LIB})
	target_compile_options(half_agere PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_agere PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_agere PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the Agere soft modem: ${DMODEM_AGERE_LIB}")
endif()

# spandsp's data modems as a peer (half_spandsp.cpp): its V.21, V.23,
# Bell 103 and V.22/V.22bis pumps (libspandsp 0.0.6, as Asterisk and
# FreeSWITCH have it) in a modem of their own
if(SPANDSP_FOUND)
	add_executable(half_spandsp half_spandsp.cpp modem_half.cpp)
	target_include_directories(half_spandsp PRIVATE ${SPANDSP_INCLUDE_DIRS})
	target_link_libraries(half_spandsp PRIVATE ${SPANDSP_LDFLAGS} ${DMODEM_LIBM})
endif()

# Motorola's SM56 soft modem as a peer (half_sm56.cpp): sm56.ko of
# sm56-06.09.05 for Fedora Core 3's kernel 2.6.9, its imports renamed
set(DMODEM_SM56_KO "${CMAKE_CURRENT_SOURCE_DIR}/sm56/sm56.ko" CACHE
	FILEPATH "sm56.ko of the Motorola SM56 soft modem (interop tests)")
if(EXISTS "${DMODEM_SM56_KO}")
	set(_sm56o ${CMAKE_CURRENT_BINARY_DIR}/sm56k.o)
	add_custom_command(OUTPUT ${_sm56o}
		COMMAND ${CMAKE_COMMAND} -DKO=${DMODEM_SM56_KO} -DOUT=${_sm56o}
			-DNM=${CMAKE_NM} -DOBJCOPY=${CMAKE_OBJCOPY}
			-P ${CMAKE_CURRENT_SOURCE_DIR}/sm56_obj.cmake
		DEPENDS ${DMODEM_SM56_KO} sm56_obj.cmake
		COMMENT "sm56.ko's imports renamed")
	add_executable(half_sm56 half_sm56.cpp modem_half.cpp ${_sm56o})
	set_source_files_properties(${_sm56o} PROPERTIES EXTERNAL_OBJECT TRUE
		GENERATED TRUE)
	target_compile_options(half_sm56 PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_sm56 PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_sm56 PRIVATE ${DMODEM_LIBM})
	# our K56flex data mode encoder into SM56's own decoder
	add_executable(k56flex_sm56 k56flex_sm56.cpp ${S}/k56flex.cpp
		${S}/k56flex_train.cpp
		${S}/k56flex_tables.cpp ${_sm56o})
	target_include_directories(k56flex_sm56 PRIVATE ${S})
	target_compile_options(k56flex_sm56 PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(k56flex_sm56 PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack -Wl,--unresolved-symbols=ignore-all)
	dmodem_add_test(k56flex_sm56 $<TARGET_FILE:k56flex_sm56>)
	set_tests_properties(k56flex_sm56 PROPERTIES LABELS sm56)
	message(STATUS "tests: the Motorola SM56 soft modem: ${DMODEM_SM56_KO}")
endif()

# PCTel's HSP soft modem as a peer (half_pctel.cpp): pctel-0.9.7-9's Intel
# AMR data pumps (lib/amr/dsp.a) and controller (lib/control.a), linked
# as they are
set(DMODEM_PCTEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/pctel" CACHE
	PATH "dsp.o and control.o of the PCTel HSP soft modem (interop tests)")
if(EXISTS "${DMODEM_PCTEL_DIR}/dsp.o" AND EXISTS "${DMODEM_PCTEL_DIR}/control.o")
	add_executable(half_pctel half_pctel.cpp modem_half.cpp ${DMODEM_PCTEL_DIR}/dsp.o
		${DMODEM_PCTEL_DIR}/control.o)
	set_source_files_properties(${DMODEM_PCTEL_DIR}/dsp.o
		${DMODEM_PCTEL_DIR}/control.o PROPERTIES EXTERNAL_OBJECT TRUE)
	target_compile_options(half_pctel PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_pctel PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_pctel PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the PCTel HSP soft modem: ${DMODEM_PCTEL_DIR}")
endif()

# Conexant's HSF soft modem as a peer (half_hsf.cpp): hsfmodem-7.80.02.06oem's
# engine (hsfengine), its AC'97 ICH codec module (hsfmc97ich) and its
# soft DAA module (hsfsoar), their sections renamed per object (and the
# ICH module's microsecond busy wait, hsfmc97ich41_, and its empty print
# function for the DAA module, hsfmc97ich57_, half_hsf.cpp's), and the
# modem's .inf and country file for its NVM
set(DMODEM_HSF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/hsf" CACHE
	PATH "objects and NVM files of the HSF soft modem (interop tests)")
if(EXISTS "${DMODEM_HSF_DIR}/hsfengine.o")
	set(_hsfo "")
	set(_weak_hsfmc97ich hsfmc97ich41_,hsfmc97ich57_)
	foreach(_b hsfengine hsfmc97ich hsfsoar)
		set(_o ${CMAKE_CURRENT_BINARY_DIR}/${_b}_r.o)
		add_custom_command(OUTPUT ${_o}
			COMMAND ${CMAKE_COMMAND} -DIN=${DMODEM_HSF_DIR}/${_b}.o
				-DOUT=${_o} -DNAME=${_b}
				"-DWEAK=${_weak_${_b}}" -DOBJDUMP=${CMAKE_OBJDUMP}
				-DOBJCOPY=${CMAKE_OBJCOPY}
				-P ${CMAKE_CURRENT_SOURCE_DIR}/hsf_obj.cmake
			DEPENDS ${DMODEM_HSF_DIR}/${_b}.o hsf_obj.cmake
			COMMENT "${_b}.o's sections renamed")
		list(APPEND _hsfo ${_o})
	endforeach()
	add_executable(half_hsf half_hsf.cpp modem_half.cpp ${_hsfo})
	set_source_files_properties(${_hsfo} PROPERTIES EXTERNAL_OBJECT TRUE
		GENERATED TRUE)
	target_compile_definitions(half_hsf PRIVATE
		HSF_NVM_DIR="${DMODEM_HSF_DIR}")
	target_compile_options(half_hsf PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_hsf PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_hsf PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the Conexant HSF soft modem: ${DMODEM_HSF_DIR}")
	# the same with its USB back end (hsfusbcd2, "Cadmus 2") in place of
	# the ICH one: half_hsf.cpp with HSF_USB
	if(EXISTS "${DMODEM_HSF_DIR}/hsfusbcd2.o")
		set(_o ${CMAKE_CURRENT_BINARY_DIR}/hsfusbcd2_r.o)
		add_custom_command(OUTPUT ${_o}
			COMMAND ${CMAKE_COMMAND} -DIN=${DMODEM_HSF_DIR}/hsfusbcd2.o
				-DOUT=${_o} -DNAME=hsfusbcd2 -DWEAK=
				-DOBJDUMP=${CMAKE_OBJDUMP} -DOBJCOPY=${CMAKE_OBJCOPY}
				-P ${CMAKE_CURRENT_SOURCE_DIR}/hsf_obj.cmake
			DEPENDS ${DMODEM_HSF_DIR}/hsfusbcd2.o hsf_obj.cmake
			COMMENT "hsfusbcd2.o's sections renamed")
		set(_hsfuo ${CMAKE_CURRENT_BINARY_DIR}/hsfengine_r.o
			${CMAKE_CURRENT_BINARY_DIR}/hsfsoar_r.o ${_o})
		add_executable(half_hsf_usb half_hsf.cpp modem_half.cpp ${_hsfuo})
		set_source_files_properties(${_hsfuo} PROPERTIES
			EXTERNAL_OBJECT TRUE GENERATED TRUE)
		target_compile_definitions(half_hsf_usb PRIVATE HSF_USB=1
			HSF_NVM_DIR="${DMODEM_HSF_DIR}")
		target_compile_options(half_hsf_usb PRIVATE ${DMODEM_M32} -g -O1)
		target_link_options(half_hsf_usb PRIVATE ${DMODEM_M32} -no-pie
			-Wl,-z,noexecstack)
		target_link_libraries(half_hsf_usb PRIVATE ${DMODEM_LIBM})
		add_dependencies(half_hsf_usb half_hsf)
	endif()
endif()

# Broadcom's V.92 soft modem for Windows as a peer (half_broadcom.cpp): its
# WDM driver (BCMSM.sys 3.4.19, a PE image) and its INF (the registry), on
# interop_windows.cpp, a Windows kernel of our own for such drivers
set(DMODEM_BROADCOM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/broadcom" CACHE
	PATH "BCMSM.sys and BCMSMwxp.inf of the Broadcom soft modem (interop tests)")
if(EXISTS "${DMODEM_BROADCOM_DIR}/BCMSM.sys")
	add_executable(half_broadcom half_broadcom.cpp interop_windows.cpp
		modem_half.cpp)
	target_compile_definitions(half_broadcom PRIVATE
		BROADCOM_SYS="${DMODEM_BROADCOM_DIR}/BCMSM.sys"
		BROADCOM_INF="${DMODEM_BROADCOM_DIR}/BCMSMwxp.inf")
	target_compile_options(half_broadcom PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_broadcom PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_broadcom PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the Broadcom soft modem: ${DMODEM_BROADCOM_DIR}")
endif()

# ESS's V.92 soft modem for Windows as a peer (half_ess.cpp): its WDM
# driver (es56hpi.sys 5.43.070, a PE image) and its INF, on
# interop_windows.cpp as Broadcom's
set(DMODEM_ESS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ess" CACHE
	PATH "es56hpi.sys and mdmzn.inf of the ESS soft modem (interop tests)")
if(EXISTS "${DMODEM_ESS_DIR}/es56hpi.sys")
	add_executable(half_ess half_ess.cpp interop_windows.cpp modem_half.cpp)
	target_compile_definitions(half_ess PRIVATE
		ESS_SYS="${DMODEM_ESS_DIR}/es56hpi.sys"
		ESS_INF="${DMODEM_ESS_DIR}/mdmzn.inf")
	target_compile_options(half_ess PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_ess PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_ess PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the ESS soft modem: ${DMODEM_ESS_DIR}")
endif()

# USRobotics' Courier V.Everything as a peer (half_courier.cpp): the whole
# modem emulated (hw/courier.hpp), its supervisor and DSP firmware from
# the flash image, the C51's own ROM, the NVRAM
set(DMODEM_USR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/usr" CACHE
	PATH "IDSDL302.ROM, c51-mask.rom and courier-nvram.bin of the Courier (interop tests)")
if(EXISTS "${DMODEM_USR_DIR}/IDSDL302.ROM")
	add_executable(half_courier half_courier.cpp modem_half.cpp)
	target_compile_definitions(half_courier PRIVATE
		COURIER_ROM="${DMODEM_USR_DIR}/IDSDL302.ROM"
		COURIER_MASK="${DMODEM_USR_DIR}/c51-mask.rom"
		COURIER_NVRAM="${DMODEM_USR_DIR}/courier-nvram.bin")
	target_compile_options(half_courier PRIVATE -O2)
	target_link_libraries(half_courier PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the USRobotics Courier: ${DMODEM_USR_DIR}")
endif()

# the Courier on the 3453B board (supervisor and DSP 2.1.1) as a peer
# (half_courier3453b.cpp): the whole modem emulated (hw/courier3453b.hpp)
# from its update image, its DSP's mask ROM read from a board and a
# parameter sector; none of them distributed: built only when the three
# are named
set(DMODEM_COURIER3453B_XMF "" CACHE FILEPATH
	"3453Bv2.1.1.xmf, the Courier 3453B's 2.1.1 update image (interop tests)")
set(DMODEM_COURIER3453B_ROM "" CACHE FILEPATH
	"the Courier 3453B DSP's 8K word mask ROM (interop tests)")
set(DMODEM_COURIER3453B_PARAMS "" CACHE FILEPATH
	"a Courier 3453B parameter sector, 4 or 16 KiB (interop tests)")
if(EXISTS "${DMODEM_COURIER3453B_XMF}" AND EXISTS "${DMODEM_COURIER3453B_ROM}"
   AND EXISTS "${DMODEM_COURIER3453B_PARAMS}")
	add_executable(half_courier3453b half_courier3453b.cpp modem_half.cpp)
	target_compile_definitions(half_courier3453b PRIVATE
		COURIER3453B_XMF="${DMODEM_COURIER3453B_XMF}"
		COURIER3453B_ROM="${DMODEM_COURIER3453B_ROM}"
		COURIER3453B_PARAMS="${DMODEM_COURIER3453B_PARAMS}")
	target_compile_options(half_courier3453b PRIVATE -O2)
	target_link_libraries(half_courier3453b PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the USRobotics Courier 3453B: ${DMODEM_COURIER3453B_XMF}")
endif()

# 3Com/Megahertz's XJ5560 / CC5560 PC Card as a peer (half_3com.cpp): its
# TMS320C5x emulated running the TC110 flash update's code
set(DMODEM_3COM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3com" CACHE
	PATH "tc110.bin, the 3Com TC110 flash (interop tests)")
if(EXISTS "${DMODEM_3COM_DIR}/tc110.bin")
	add_executable(half_3com half_3com.cpp modem_half.cpp)
	target_compile_definitions(half_3com PRIVATE
		TC110_FLASH="${DMODEM_3COM_DIR}/tc110.bin")
	target_compile_options(half_3com PRIVATE -O2)
	target_link_libraries(half_3com PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the 3Com TC110 PC Card: ${DMODEM_3COM_DIR}")
endif()

# Intel's 537EP soft modem as a peer (half_intel.cpp): the core of Intel's
# Intel537EP 2.37.50.1 driver for Fedora Core 1 (537core.lib) with its
# country tables (wwh_dflt.c); its own exit, index and pow renamed, and
# IPP's CPU type and cycle counter made weak (half_intel.cpp's)
set(DMODEM_INTEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/intel" CACHE
	PATH "537core.lib and wwh_dflt.c of the Intel 537EP soft modem (interop tests)")
if(EXISTS "${DMODEM_INTEL_DIR}/537core.lib")
	set(_io ${CMAKE_CURRENT_BINARY_DIR}/537core_r.o)
	add_custom_command(OUTPUT ${_io}
		COMMAND ${CMAKE_OBJCOPY} --redefine-sym exit=intel_core_exit
			--redefine-sym index=intel_core_index
			--redefine-sym pow=intel_core_pow
			--weaken-symbol=ippCoreGetCpuType
			--weaken-symbol=ipp_get_pentium_counter
			${DMODEM_INTEL_DIR}/537core.lib ${_io}
		DEPENDS ${DMODEM_INTEL_DIR}/537core.lib
		COMMENT "537core.lib's symbols renamed")
	add_executable(half_intel half_intel.cpp modem_half.cpp
		${DMODEM_INTEL_DIR}/wwh_dflt.c ${_io})
	set_source_files_properties(${_io} PROPERTIES EXTERNAL_OBJECT TRUE
		GENERATED TRUE)
	set_source_files_properties(${DMODEM_INTEL_DIR}/wwh_dflt.c PROPERTIES
		COMPILE_OPTIONS "-w")
	target_compile_options(half_intel PRIVATE ${DMODEM_M32} -g -O1)
	target_link_options(half_intel PRIVATE ${DMODEM_M32} -no-pie
		-Wl,-z,noexecstack)
	target_link_libraries(half_intel PRIVATE ${DMODEM_LIBM})
	message(STATUS "tests: the Intel 537EP soft modem: ${DMODEM_INTEL_DIR}")
endif()

# the interop tests: calls between the open modem and each of the modems
# above (interop_test.cpp, through interop_call.cpp: what a call does is in
# its environment, NET for netsim's G.711 network, STREAM, EXPECT_B, ...).
# One test program a label; each call writes its modem logs to its
# test's directory of the run's test logs (test-logs/<run>/<test>/), or
# run by hand, logs/<test>/.  The calls run as fast as they can, on the
# line's time, which the driver carries with flow control (line_flow.h), a
# little nicer.  The number of jobs of ctest does not change a result.
# interop_call makes one by hand.
add_library(interop_driver STATIC interop_call.cpp)
# (line_flow.h)
target_include_directories(interop_driver PRIVATE
	${PROJECT_SOURCE_DIR}/frontend/dmodemd)
dmodem_flags(interop_driver)
target_link_libraries(interop_driver PUBLIC Threads::Threads)
dmodem_test_exe(interop_call interop_call_main.cpp)
target_link_libraries(interop_call PRIVATE interop_driver)
set(_progs "HALF_SMARTLINK=\"$<TARGET_FILE:half_smartlink>\""
	"HALF_OPEN=\"$<TARGET_FILE:half_open>\""
	"HALF_OPEN8=\"$<TARGET_FILE:half_open8>\"")
foreach(_p agere sm56 spandsp pctel hsf hsf_usb broadcom intel ess hda
		courier courier3453b 3com)
	if(TARGET half_${_p})
		string(TOUPPER ${_p} _u)
		list(APPEND _progs "HALF_${_u}=\"$<TARGET_FILE:half_${_p}>\"")
	endif()
endforeach()
function(interop_tests label)
	set(_n ${label}_test)
	dmodem_test_exe(${_n} interop_test.cpp ${S}/tones.cpp)
	target_compile_definitions(${_n} PRIVATE ${_progs}
		"NETSIM=\"$<TARGET_FILE:netsim>\""
		"INTEROP_LOG_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/logs\""
		"INTEROP_LABEL=\"${label}\"")
	target_link_libraries(${_n} PRIVATE interop_driver)
	dmodem_gtest(${_n} LABELS ${label})
endfunction()
# Smart Link's original library (half_smartlink), and two open modems
# (through the AMR codecs too, when netsim has them)
interop_tests(smartlink)
interop_tests(open)
if(AMR_FOUND)
	target_compile_definitions(open_test PRIVATE INTEROP_HAVE_AMR)
endif()
if(TARGET half_agere)
	interop_tests(agere)
endif()
# spandsp's modems (its own label: CI's "spandsp" are quick)
if(TARGET half_spandsp)
	interop_tests(spanpeer)
endif()
foreach(_l sm56 pctel hsf)
	if(TARGET half_${_l})
		interop_tests(${_l})
	endif()
endforeach()
if(TARGET half_broadcom)
	interop_tests(broadcom)
endif()
if(TARGET half_intel)
	interop_tests(intel)
endif()
if(TARGET half_ess)
	interop_tests(ess)
endif()
# the emulated Courier (HST, V.FC, V.34 against the open modem)
if(TARGET half_courier)
	interop_tests(courier)
endif()
# the emulated 3Com TC110 PC Card (V.34 against the open modem)
if(TARGET half_3com)
	interop_tests(3com)
endif()
# the open modem on the emulated HD-audio modem codec (half_hda)
interop_tests(hda)
# netsim ringing the line (NET_RING) as each country's rings
interop_tests(ring)
# adaptive answer (+FAA=1): fax senders and data callers of each modem
# into the open modem, which finds out which the call is
interop_tests(adaptive)
