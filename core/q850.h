/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    q850.h - the Q.850 cause values of a call's end: their text (for
 *             AT+CEER), the value of a SIP status code (RFC 3398 8.2.6.1)
 *             and of a SIP Reason header (RFC 3326)
 */
#ifndef DMODEM_CORE_Q850_H
#define DMODEM_CORE_Q850_H

#include <string_view>

#include <modem_defs.h>

namespace dcore {
namespace q850 {

/* the cause values that this code names */
enum Cause : u8 {
	NONE = 0, UNALLOCATED = 1, NO_ROUTE = 3, NORMAL_CLEARING = 16,
	USER_BUSY = 17, NO_USER_RESPONDING = 18, NO_ANSWER = 19,
	CALL_REJECTED = 21, NUMBER_CHANGED = 22, EXCHANGE_ROUTING_ERROR = 25,
	DESTINATION_OUT_OF_ORDER = 27, INVALID_NUMBER_FORMAT = 28,
	NORMAL_UNSPECIFIED = 31, NO_CIRCUIT = 34, NETWORK_OUT_OF_ORDER = 38,
	TEMPORARY_FAILURE = 41, BEARER_NOT_AVAILABLE = 58,
	SERVICE_NOT_AVAILABLE = 63, BEARER_NOT_IMPLEMENTED = 65,
	SERVICE_NOT_IMPLEMENTED = 79, INCOMPATIBLE_DESTINATION = 88,
	INVALID_MESSAGE = 95, MANDATORY_IE_MISSING = 96,
	MESSAGE_TYPE_NONEXISTENT = 97, IE_NONEXISTENT = 99,
	INVALID_IE_CONTENTS = 100, MESSAGE_NOT_COMPATIBLE = 101,
	TIMER_EXPIRY = 102, PROTOCOL_ERROR = 111, INTERWORKING = 127,
};

/* the text of cause value c (Q.850 Table 1), in short words; the text of
   its class for a value that this code does not name */
const char *text(u8 c);
/* the cause value of a SIP final response's status code (RFC 3398
   8.2.6.1); 0 for a code that is not a failure */
u8 from_sip(int status);
/* the cause value in a Reason header's value (RFC 3326: the first
   reason with the protocol "Q.850" and a "cause" parameter); 0 for
   none */
u8 from_reason(std::string_view value);

} // namespace q850
} // namespace dcore

#endif
