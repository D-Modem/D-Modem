/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dte_guard.cpp - a check of the first lines of a TCP DTE connection
 *                    (dte_guard.h)
 *
 */
#include "dte_guard.h"

#include <cctype>
#include <cstring>

namespace dmd {

namespace {

/* the HTTP methods that the check knows */
const char *const METHODS[] = { "GET",	   "POST",   "PUT",   "HEAD",
				"OPTIONS", "DELETE", "PATCH", "CONNECT" };

const char HOST[] = "host:";

/* true if s is a prefix of word, or word is a prefix of s; case is
   significant only if exact is true */
bool overlaps(const std::string &s, const char *word, bool exact)
{
	size_t n = std::strlen(word);
	for (size_t i = 0; i < s.size() && i < n; i++) {
		char a = s[i], b = word[i];
		if (!exact) {
			a = static_cast<char>(
				std::tolower(static_cast<unsigned char>(a)));
			b = static_cast<char>(
				std::tolower(static_cast<unsigned char>(b)));
		}
		if (a != b)
			return false;
	}
	return true;
}

/* true if s starts with a known method and a space ("POST ") */
bool starts_with_method(const std::string &s)
{
	for (const char *m : METHODS) {
		size_t n = std::strlen(m);
		if (s.size() > n && s.compare(0, n, m) == 0 && s[n] == ' ')
			return true;
	}
	return false;
}

/* true if s (a line, after spaces and tabs) starts with "AT" or "A/",
   in any case: the modem does it as a command */
bool at_command(const std::string &s)
{
	size_t i = s.find_first_not_of(" \t");
	if (i == std::string::npos || i + 1 >= s.size())
		return false;
	char a = static_cast<char>(
		std::toupper(static_cast<unsigned char>(s[i])));
	char b = static_cast<char>(
		std::toupper(static_cast<unsigned char>(s[i + 1])));
	return a == 'A' && (b == 'T' || b == '/');
}

} // namespace

/* see dte_guard.h */
bool DteGuard::request_line(const std::string &line)
{
	for (const char *m : METHODS) {
		size_t n = std::strlen(m);
		if (line.size() <= n || line.compare(0, n, m) != 0 ||
		    line[n] != ' ')
			continue;
		/* the target: one or more characters that are not spaces */
		size_t t = n + 1, e = t;
		while (e < line.size() &&
		       !std::isspace(static_cast<unsigned char>(line[e])))
			e++;
		if (e == t)
			return false;
		static const char V[] = " HTTP/1.";
		size_t vn = sizeof(V) - 1;
		return line.size() > e + vn &&
		       line.compare(e, vn, V) == 0 &&
		       (line[e + vn] == '0' || line[e + vn] == '1');
	}
	return false;
}

/* true if s can be the start of a line that closes the connection: an
   HTTP request line (only as the first line) or a "Host:" header */
bool DteGuard::may_be_request(const std::string &s) const
{
	if (overlaps(s, HOST, false))
		return true;
	if (seen_line_)
		return false;
	for (const char *m : METHODS) {
		std::string w = std::string(m) + " ";
		if (overlaps(s, w.c_str(), true))
			return true;
	}
	return false;
}

/* see dte_guard.h */
bool DteGuard::feed(const char *p, size_t n, std::string *out)
{
	for (size_t i = 0; i < n; i++) {
		if (done_) {
			out->append(p + i, n - i);
			return true;
		}
		char c = p[i];
		if (c == '\r' || c == '\n') {
			if (line_.empty()) {
				out->push_back(c);
				continue;
			}
			if (hold_) {
				if (!seen_line_ && request_line(line_))
					return false;
				out->append(line_);
			}
			done_ = at_command(line_);
			seen_line_ = true;
			line_.clear();
			hold_ = true;
			out->push_back(c);
			continue;
		}
		if (!hold_) {
			/* (only the start of the line is necessary) */
			if (line_.size() < 8)
				line_.push_back(c);
			out->push_back(c);
			continue;
		}
		line_.push_back(c);
		if (line_.size() == sizeof(HOST) - 1 &&
		    overlaps(line_, HOST, false))
			return false;
		if (!seen_line_ && starts_with_method(line_)) {
			if (line_.size() > HOLD_MAX)
				return false;
			continue;
		}
		if (may_be_request(line_))
			continue;
		out->append(line_);
		hold_ = false;
		if (line_.size() > 8)
			line_.resize(8);
	}
	return true;
}

/* see dte_guard.h */
void DteGuard::stop(std::string *out)
{
	if (!done_ && hold_)
		out->append(line_);
	line_.clear();
	done_ = true;
}

/* see dte_guard.h */
void DteGuard::reset()
{
	line_.clear();
	hold_ = true;
	seen_line_ = false;
	done_ = false;
}

} // namespace dmd
