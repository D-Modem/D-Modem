/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    spandsp_log.h - the log level that the spandsp tests give
 *                    span_log_set_level()
 *
 *    spandsp gives the "show" flags and the levels as two unnamed
 *    enums, and C++26 refuses | between two different enums.
 *
 */
#ifndef DMODEM_SPANDSP_LOG_H
#define DMODEM_SPANDSP_LOG_H

#include <spandsp.h>

/* the tag of each line shown, and the protocol flow (SPAN_LOG_FLOW) */
constexpr int SPANDSP_LOG_FLOW_TAGGED =
	static_cast<int>(SPAN_LOG_SHOW_TAG) | static_cast<int>(SPAN_LOG_FLOW);

#endif
