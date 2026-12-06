/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    national.h - the national rules that the modem applies by itself,
 *                 by the country of modem_homolog.h
 *
 *    Rules        the limits of a country: the least time from the ring
 *                 signal to the auto answer, the least DTMF tone and
 *                 pause, the most time S7 can give, the least time on
 *                 hook before a new call, and the repeated call attempts
 *    CallAttempts the numbers whose last calls were not successful: a new
 *                 call to one of them is DELAYED until the country's
 *                 time has passed, and BLACKLISTED after the country's
 *                 highest number of attempts
 *
 *    The sources are on the details pages of docs/standards:
 *    ETS 300 001 (5.6.7, 6.3.1), TBR 21 and ES 203 021 (4.8.3, 4.9),
 *    AS/CA S002 (5.3.5.5, 5.5.1.9), PTC 200 and the rules of Japan.
 */
#ifndef DMODEM_CORE_NATIONAL_H
#define DMODEM_CORE_NATIONAL_H

#include <string>
#include <vector>

#include <modem_defs.h>

namespace dcore {
namespace national {

/* the limits of a country; 0 is "no limit" */
struct Rules {
	/* the least time from the start of the ring signal to the auto
	   answer, ms */
	u32 answer_min_ms = 0;
	/* the least DTMF tone and pause, ms (S11 sets the two) */
	u16 dtmf_min_ms = 0;
	/* the most time to wait for the answer after dialling, s (S7) */
	u16 wait_max_s = 0;
	/* the least time on hook before a new call, ms: after a call
	   that we made, and after a call that we answered */
	u16 onhook_min_ms = 0, onhook_after_in_ms = 0;
	/* repeated call attempts to one number after unsuccessful calls:
	   the least time before attempt 2 to attempt retry_short + 1, s
	   (t10), and before each attempt after them, s (t11) */
	u16 retry_first_s = 0, retry_next_s = 0;
	u8 retry_short = 1;
	/* the highest number of unsuccessful attempts in a series (0: no
	   limit); a new series starts after series_min minutes */
	u8 retry_max = 0;
	u16 series_min = 0;
	/* the data transmit level, dB below 0 dBm0 (S91): the default (0:
	   9, the level of the pumps), the least (0: 9), and whether the
	   user cannot change it (ETS 300 001 4.4.2.2, AS/CA S002) */
	u8 tx_level = 0, tx_level_min = 0;
	bool tx_level_fixed = false;
};

/* the rules of the country that modem_homolog.h names name (null: the
   rules of no country, all 0) */
const Rules &rules(const char *name);

/* the unsuccessful calls of each number */
class CallAttempts {
public:
	/* what a new call to a number may do */
	enum class Verdict { Ok, Delayed, Blacklisted };

	/* a new call to number at now_ms, by the rules r */
	Verdict check(const std::string &number, u64 now_ms,
		      const Rules &r);
	/* the call to number at now_ms was not successful */
	void failed(const std::string &number, u64 now_ms, const Rules &r);
	/* the call to number was successful: a new series */
	void succeeded(const std::string &number);
	/* the numbers that are delayed now (verdict Delayed), and the
	   numbers that are blacklisted (verdict Blacklisted) */
	std::vector<std::string> listed(Verdict v, u64 now_ms,
					const Rules &r);
	/* the dial string as a number: its digits, *, #, A to D and +
	   (the dial modifiers and the spaces are not part of it) */
	static std::string number_of(const char *dial);

	/* the most numbers kept: the oldest goes for a new one */
	static constexpr size_t MAX_NUMBERS = 20;

private:
	struct Entry {
		std::string number;
		u8 failures = 0;        /* in this series */
		u64 first_ms = 0;       /* the first failure of the series */
		u64 last_ms = 0;        /* the last failure */
	};
	/* the entry of number, its series ended by now_ms taken out; null
	   for none */
	Entry *find(const std::string &number, u64 now_ms, const Rules &r);
	/* the verdict for e at now_ms */
	static Verdict verdict(const Entry &e, u64 now_ms, const Rules &r);

	std::vector<Entry> v_;
};

} // namespace national
} // namespace dcore

#endif
