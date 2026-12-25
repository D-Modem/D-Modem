/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    quirks.cpp - the quirks of the line's equipment (quirks.h)
 *
 */

#include "quirks.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include <modem_defs.h>

#include "log.h"

namespace dcore {
namespace quirks {

const Quirk TABLE[] = {
	{ "fritzbox", MODEM_QUIRK_FRITZBOX },
};
const size_t COUNT = std::size(TABLE);

namespace {

/* the bit of word w (n characters): a name of TABLE, or a number whose
   bits are all quirks; 0 if it is neither */
u32 word_bit(const char *w, size_t n)
{
	if (std::isdigit(static_cast<unsigned char>(w[0]))) {
		char *end;
		unsigned long v = std::strtoul(w, &end, 0);
		bool all_digits = static_cast<size_t>(end - w) == n;
		return all_digits && v && !(v & ~u32(MODEM_QUIRK_ALL)) ?
			static_cast<u32>(v) : 0;
	}
	for (const Quirk &q : TABLE) {
		if (std::strlen(q.name) != n)
			continue;
		size_t i = 0;
		while (i < n && std::tolower(static_cast<unsigned char>(w[i])) ==
		       q.name[i])
			i++;
		if (i == n)
			return q.bit;
	}
	return 0;
}

} // namespace

/* see quirks.h */
u32 parse(const char *s, std::string *bad)
{
	static const char SEP[] = ", +\t";
	u32 set = 0;

	if (!s)
		return 0;
	while (*s) {
		s += std::strspn(s, SEP);
		size_t n = std::strcspn(s, SEP);
		if (!n)
			break;
		if (u32 b = word_bit(s, n))
			set |= b;
		else if (bad) {
			if (!bad->empty())
				*bad += ",";
			bad->append(s, n);
		}
		s += n;
	}
	return set;
}

/* see quirks.h */
u32 from_env()
{
	std::string bad;
	u32 set = parse(std::getenv("DMODEM_QUIRKS"), &bad);

	if (!bad.empty())
		log_printf(1, "quirks: DMODEM_QUIRKS: not a quirk: %s\n",
			   bad.c_str());
	return set;
}

} // namespace quirks
} // namespace dcore
