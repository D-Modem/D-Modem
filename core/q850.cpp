/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    q850.cpp - the Q.850 cause values of a call's end (q850.h)
 */

#include "q850.h"

#include <cctype>

namespace dcore {
namespace q850 {

/* see q850.h */
const char *text(u8 c)
{
	switch (c) {
	case NONE: return "No cause";
	case UNALLOCATED: return "Unallocated number";
	case NO_ROUTE: return "No route to destination";
	case NORMAL_CLEARING: return "Normal call clearing";
	case USER_BUSY: return "User busy";
	case NO_USER_RESPONDING: return "No user responding";
	case NO_ANSWER: return "No answer from user";
	case CALL_REJECTED: return "Call rejected";
	case NUMBER_CHANGED: return "Number changed";
	case EXCHANGE_ROUTING_ERROR: return "Exchange routing error";
	case DESTINATION_OUT_OF_ORDER: return "Destination out of order";
	case INVALID_NUMBER_FORMAT: return "Invalid number format";
	case NORMAL_UNSPECIFIED: return "Normal, unspecified";
	case NO_CIRCUIT: return "No circuit available";
	case NETWORK_OUT_OF_ORDER: return "Network out of order";
	case TEMPORARY_FAILURE: return "Temporary failure";
	case BEARER_NOT_AVAILABLE: return "Bearer not available";
	case SERVICE_NOT_AVAILABLE: return "Service not available";
	case BEARER_NOT_IMPLEMENTED: return "Bearer not implemented";
	case SERVICE_NOT_IMPLEMENTED: return "Service not implemented";
	case INCOMPATIBLE_DESTINATION: return "Incompatible destination";
	case INVALID_MESSAGE: return "Invalid message";
	case MANDATORY_IE_MISSING: return "Mandatory element missing";
	case MESSAGE_TYPE_NONEXISTENT: return "Message type nonexistent";
	case IE_NONEXISTENT: return "Element nonexistent";
	case INVALID_IE_CONTENTS: return "Invalid element contents";
	case MESSAGE_NOT_COMPATIBLE: return "Message not compatible";
	case TIMER_EXPIRY: return "Recovery on timer expiry";
	case PROTOCOL_ERROR: return "Protocol error";
	case INTERWORKING: return "Interworking";
	default:
		break;
	}
	/* (the classes of Q.850 2.2.5) */
	if (c < 32)
		return "Normal event";
	if (c < 48)
		return "Resource unavailable";
	if (c < 64)
		return "Service not available";
	if (c < 80)
		return "Service not implemented";
	if (c < 96)
		return "Invalid message";
	if (c < 112)
		return "Protocol error";
	return "Interworking";
}

/* see q850.h */
u8 from_sip(int status)
{
	switch (status) {
	case 401: case 402: case 403: case 407: case 603:
		return CALL_REJECTED;
	case 404: case 485: case 604:
		return UNALLOCATED;
	case 405:
		return SERVICE_NOT_AVAILABLE;
	case 406: case 415: case 501:
		return SERVICE_NOT_IMPLEMENTED;
	case 408: case 504:
		return TIMER_EXPIRY;
	case 410:
		return NUMBER_CHANGED;
	case 480:
		return NO_USER_RESPONDING;
	case 482: case 483:
		return EXCHANGE_ROUTING_ERROR;
	case 484:
		return INVALID_NUMBER_FORMAT;
	case 486: case 600:
		return USER_BUSY;
	case 502:
		return DESTINATION_OUT_OF_ORDER;
	case 606:
		return BEARER_NOT_AVAILABLE;
	case 400: case 481: case 500: case 503:
		return TEMPORARY_FAILURE;
	default:
		break;
	}
	return status >= 400 && status <= 699 ? INTERWORKING : NONE;
}

namespace {

/* a and b are the same, case ignored */
bool same(std::string_view a, std::string_view b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); i++)
		if (tolower(static_cast<unsigned char>(a[i])) !=
		    tolower(static_cast<unsigned char>(b[i])))
			return false;
	return true;
}

/* s without the spaces and tabs at its two ends */
std::string_view trim(std::string_view s)
{
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
		s.remove_prefix(1);
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
		s.remove_suffix(1);
	return s;
}

} // namespace

/* see q850.h */
u8 from_reason(std::string_view value)
{
	/* reason-value *( "," reason-value ); reason-value = protocol
	   *( ";" reason-params ); a quoted text has no ',' or ';' that
	   ends a part */
	size_t at = 0;
	while (at <= value.size()) {
		size_t end = at;
		bool quoted = false;
		while (end < value.size() && (quoted || value[end] != ',')) {
			if (value[end] == '"')
				quoted = !quoted;
			end++;
		}
		std::string_view r = value.substr(at, end - at);
		size_t semi = r.find(';');
		if (same(trim(r.substr(0, semi)), "Q.850")) {
			while (semi != std::string_view::npos) {
				r.remove_prefix(semi + 1);
				semi = r.find(';');
				std::string_view p = trim(r.substr(0, semi));
				size_t eq = p.find('=');
				if (eq == std::string_view::npos ||
				    !same(trim(p.substr(0, eq)), "cause"))
					continue;
				std::string_view v = trim(p.substr(eq + 1));
				unsigned n = 0;
				if (v.empty() || v.size() > 3)
					return NONE;
				for (char c : v) {
					if (c < '0' || c > '9')
						return NONE;
					n = n * 10 + static_cast<unsigned>(c - '0');
				}
				return n <= 127 ? static_cast<u8>(n) : static_cast<u8>(NONE);
			}
		}
		at = end + 1;
	}
	return NONE;
}

} // namespace q850
} // namespace dcore
