/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    quirks.h - the quirks of the line's equipment that the pumps work
 *               around (MODEM_QUIRK_* of modem_defs.h): their names,
 *               and DMODEM_QUIRKS, the default of AT+QRK.
 *
 */

#ifndef DCORE_QUIRKS_H
#define DCORE_QUIRKS_H

#include <string>

#include "dm_types.h"

namespace dcore {
namespace quirks {

/* one quirk: its name (lower case) and its MODEM_QUIRK_* bit */
struct Quirk {
	const char *name;
	u32 bit;
};

/* the quirks that have a name, and their count */
extern const Quirk TABLE[];
extern const size_t COUNT;

/* The set of quirks in text s: names (any case) or numbers, with a
   comma, a space or a '+' between them ("fritzbox", "1").  A word that
   is not a quirk goes into *bad (nullptr: not told), and the set leaves
   it out. */
u32 parse(const char *s, std::string *bad);

/* The set of quirks in the environment variable DMODEM_QUIRKS (0 when it
   is not set): the default of AT+QRK. */
u32 from_env();

} // namespace quirks
} // namespace dcore

#endif /* DCORE_QUIRKS_H */
