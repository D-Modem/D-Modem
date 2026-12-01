/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dte_guard.h - a check of the first lines of a TCP DTE connection
 *                  (windows_dte.cpp's TcpDte)
 *
 *    A web browser can send an HTTP request to a TCP port on the same
 *    computer. The modem ignores the request line and the headers, but
 *    it does the AT commands in the body. Thus, the TCP DTE uses this
 *    check, and it closes a connection that is an HTTP request:
 *
 *    - the first line that is not empty is an HTTP request line
 *      ("^(GET|POST|PUT|HEAD|OPTIONS|DELETE|PATCH|CONNECT) \S+
 *      HTTP/1\.[01]"), or
 *    - a line starts with "Host:" (any case) before the first AT
 *      command.
 *
 *    The check holds back the start of a line while it can be one of
 *    these (for example "POS" or "Ho"). It gives all other characters
 *    to the modem immediately, so that the echo of a terminal does not
 *    stop. After the first line that starts with "AT" or "A/", the
 *    check stops.
 *
 */
#ifndef DMODEMD_DTE_GUARD_H
#define DMODEMD_DTE_GUARD_H

#include <cstddef>
#include <string>

namespace dmd {

/* see above */
class DteGuard {
public:
	/* the longest request line that the check holds back; a longer
	   one closes the connection */
	enum : size_t { HOLD_MAX = 1024 };

	/* n characters from the connection: the characters that can go to
	   the modem now are added to out. False: close the connection, and
	   do not give out to the modem */
	bool feed(const char *p, size_t n, std::string *out);
	/* stop the check: the characters that it holds are added to out */
	void stop(std::string *out);
	/* the number of characters that the check holds now */
	size_t held() const { return hold_ ? line_.size() : 0; }
	/* true when the check stopped */
	bool done() const { return done_; }
	/* start again, for a new connection */
	void reset();

	/* true if line (with no CR or LF) is an HTTP request line */
	static bool request_line(const std::string &line);

private:
	bool may_be_request(const std::string &s) const;

	std::string line_;
	bool hold_ = true, seen_line_ = false, done_ = false;
};

} // namespace dmd

#endif
