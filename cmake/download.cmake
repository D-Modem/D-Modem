# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# dmodem_download(): download a file while configuring, with retries and
# an optional download cache.
#
# GitHub's release-asset servers sometimes send an error for a short time
# (for example HTTP 618 from release-assets.githubusercontent.com). One
# failed request must not stop the build. This function tries the
# download again after 5, 10, 20 and 40 seconds. It checks the SHA-256 of
# the file on each attempt.
#
# DMODEM_DOWNLOAD_CACHE (a CMake variable or an environment variable): a
# directory that keeps the downloaded files. If the directory has the
# file with the correct SHA-256, the function copies it and does not
# download. CI keeps this directory with actions/cache.
include_guard(GLOBAL)

if(NOT DEFINED DMODEM_DOWNLOAD_CACHE AND DEFINED ENV{DMODEM_DOWNLOAD_CACHE})
	file(TO_CMAKE_PATH "$ENV{DMODEM_DOWNLOAD_CACHE}" DMODEM_DOWNLOAD_CACHE)
endif()
set(DMODEM_DOWNLOAD_CACHE "${DMODEM_DOWNLOAD_CACHE}" CACHE PATH
	"a directory that keeps downloaded tarballs (empty: none)")

# Summary: Download URL to FILE and check its SHA-256. Try again up to
# four times when the download fails. On the last failure, stop with a
# fatal error that gives HINT. If DMODEM_DOWNLOAD_CACHE is set, use the
# file in that directory when it has the correct SHA-256, and keep a new
# download there.
function(dmodem_download url file sha256 hint)
	set(_cached "")
	if(DMODEM_DOWNLOAD_CACHE)
		get_filename_component(_name ${file} NAME)
		set(_cached ${DMODEM_DOWNLOAD_CACHE}/${_name})
		if(EXISTS ${_cached})
			file(SHA256 ${_cached} _have)
			if(_have STREQUAL sha256)
				message(STATUS "download: ${_name} from ${DMODEM_DOWNLOAD_CACHE}")
				configure_file(${_cached} ${file} COPYONLY)
				return()
			endif()
		endif()
	endif()
	set(_wait 5)
	foreach(_try RANGE 1 5)
		# (no EXPECTED_HASH: with it, a failed download is a CMake error
		# that fails the configure step, even after a later attempt
		# passes)
		file(DOWNLOAD ${url} ${file} STATUS _st TLS_VERIFY ON)
		list(GET _st 0 _code)
		if(_code EQUAL 0)
			file(SHA256 ${file} _have)
			if(NOT _have STREQUAL sha256)
				set(_code 1)
				set(_st "1;SHA-256 ${_have}, not ${sha256}")
			endif()
		endif()
		if(_code EQUAL 0)
			if(_cached)
				configure_file(${file} ${_cached} COPYONLY)
			endif()
			return()
		endif()
		file(REMOVE ${file})
		if(_try LESS 5)
			message(STATUS "download: ${url} failed (${_st}), "
				"attempt ${_try} of 5, next attempt in ${_wait} s")
			execute_process(COMMAND ${CMAKE_COMMAND} -E sleep ${_wait})
			math(EXPR _wait "${_wait} * 2")
		endif()
	endforeach()
	message(FATAL_ERROR "download: can't fetch ${url}: ${_st} (${hint})")
endfunction()
