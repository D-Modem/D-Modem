# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# dmodem_download(): download a file while configuring, with retries.
#
# GitHub's release-asset servers sometimes send an error for a short time
# (for example HTTP 618 from release-assets.githubusercontent.com). One
# failed request must not stop the build. This function tries the
# download again after 5, 10, 20 and 40 seconds. It checks the SHA-256 of
# the file on each attempt.
include_guard(GLOBAL)

# Summary: Download URL to FILE and check its SHA-256. Try again up to
# four times when the download fails. On the last failure, stop with a
# fatal error that gives HINT.
function(dmodem_download url file sha256 hint)
	set(_wait 5)
	foreach(_try RANGE 1 5)
		file(DOWNLOAD ${url} ${file}
			EXPECTED_HASH SHA256=${sha256}
			STATUS _st TLS_VERIFY ON)
		list(GET _st 0 _code)
		if(_code EQUAL 0)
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
