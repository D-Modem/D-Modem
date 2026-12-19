/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    national.cpp - the national rules that the modem applies by itself
 *                   (national.h)
 */

#include "national.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace dcore {
namespace national {

namespace {

/* The rules of TBR 21 and ES 203 021, which the countries of the
   European Economic Area, Switzerland and the United Kingdom use (and
   the country CTR21EUROPE):
   1.5 s on hook before a new call (4.9), 5 s at least between two
   attempts and 15 attempts at most (4.8.3).  A series that has no
   national time ends after 120 minutes, as in Germany. */
constexpr Rules tbr21(u16 first_s = 5, u16 next_s = 5)
{
	Rules r;
	r.onhook_min_ms = 1500;
	r.onhook_after_in_ms = 1500;
	r.retry_first_s = first_s;
	r.retry_next_s = next_s;
	r.retry_max = 15;
	r.series_min = 120;
	return r;
}

/* r with the least time from the ring signal to the answer, ms */
constexpr Rules answer_min(Rules r, u32 ms)
{
	r.answer_min_ms = ms;
	return r;
}

/* ETS 300 001 table 5.6.7.1 (t10 in s, t11 in minutes as s) and the
   national notes; table 6.3.1 (t1).  TBR 21 4.8.3's 5 s is the least:
   Denmark's t10 and t11 (2 s) and Sweden's t10 (3 s) are below it. */
constexpr Rules R_5_60 = tbr21(5, 60);
constexpr Rules R_AT = tbr21(5, 30);
constexpr Rules R_BE = answer_min(R_5_60, 4000);
constexpr Rules R_CY = answer_min(R_5_60, 6000);
constexpr Rules R_IT = answer_min(R_5_60, 6000);
constexpr Rules R_LU = answer_min(R_5_60, 5000);
constexpr Rules R_DK = tbr21(5, 5);
constexpr Rules R_PL = tbr21(5, 120);
constexpr Rules R_PT = tbr21(60, 60);
constexpr Rules R_SE = tbr21(5, 60);
/* Germany: 30 s between attempts */
constexpr Rules R_DE = tbr21(30, 30);

/* Bulgaria: 5 s before attempts 2 and 3, 60 s before each attempt
   after them, 12 attempts at most */
constexpr Rules bulgaria()
{
	Rules r = tbr21(5, 60);
	r.retry_short = 2;
	r.retry_max = 12;
	return r;
}
constexpr Rules R_BG = bulgaria();

/* France: 2 s on hook after a call that we made, 6 s after a call that
   we answered; 1 minute before a new attempt; 5 s from the ring signal
   to the answer */
constexpr Rules france()
{
	Rules r = tbr21(60, 60);
	r.onhook_min_ms = 2000;
	r.onhook_after_in_ms = 6000;
	r.answer_min_ms = 5000;
	/* (4.4.2.2: the factory level -10 dBm, the user can change it) */
	r.tx_level = 10;
	return r;
}
constexpr Rules R_FR = france();

/* ETS 300 001 4.4.2.2: a transmit level of -10 dBm that the user cannot
   change (the Czech Republic: 30 s between attempts too) */
constexpr Rules fixed_10(Rules r)
{
	r.tx_level = 10;
	r.tx_level_fixed = true;
	return r;
}
constexpr Rules R_CZ = fixed_10(tbr21(30, 30));
constexpr Rules R_ES = fixed_10(tbr21());

/* AS/CA S002: 5 s between attempts and 15 attempts at most (5.3.5.5);
   50 ms of DTMF tone and 70 ms of pause at least (5.5.1.9), S11 sets
   the two; the data level 1 dB under the pumps' (5.4.2.3) */
constexpr Rules australia()
{
	Rules r;
	r.dtmf_min_ms = 70;
	/* (5.4.2.3: -10 dBm at most, as a mean over 1 minute) */
	r.tx_level = 10;
	r.tx_level_min = 10;
	r.retry_first_s = 5;
	r.retry_next_s = 5;
	r.retry_max = 15;
	r.series_min = 120;
	return r;
}
constexpr Rules R_AU = australia();

/* PTC 200: 3 s from the ring signal to the answer; 10 attempts in 30
   minutes, with 30 s on hook between them */
constexpr Rules new_zealand()
{
	Rules r;
	r.answer_min_ms = 3000;
	r.retry_first_s = 30;
	r.retry_next_s = 30;
	r.retry_max = 10;
	r.series_min = 30;
	return r;
}
constexpr Rules R_NZ = new_zealand();

/* Japan: on hook 2 minutes after the dialling when there is no
   answer */
constexpr Rules japan()
{
	Rules r;
	r.wait_max_s = 120;
	return r;
}
constexpr Rules R_JP = japan();

constexpr Rules R_TBR21 = tbr21();
constexpr Rules R_NONE = Rules();

/* the countries with rules, by the names of homolog_data.cpp */
const struct {
	const char *name;
	const Rules *rules;
} COUNTRIES[] = {
	{ "AUSTRALIA", &R_AU }, { "AUSTRIA", &R_AT }, { "BELGIUM", &R_BE },
	{ "BULGARIA", &R_BG }, { "CTR21EUROPE", &R_TBR21 }, { "CYPRUS", &R_CY },
	{ "CZECH_REPUBLIC", &R_CZ }, { "DENMARK", &R_DK },
	{ "ESTONIA", &R_TBR21 }, { "FINLAND", &R_5_60 }, { "FRANCE", &R_FR },
	{ "GERMANY", &R_DE }, { "GREECE", &R_5_60 }, { "HUNGARY", &R_5_60 },
	{ "ICELAND", &R_5_60 }, { "IRELAND", &R_5_60 }, { "ITALY", &R_IT },
	{ "JAPAN", &R_JP }, { "LATVIA", &R_TBR21 },
	{ "LITHUANIA", &R_TBR21 }, { "LUXEMBOURG", &R_LU },
	{ "MALTA", &R_TBR21 }, { "NETHERLANDS", &R_5_60 },
	{ "NEW_ZEALAND", &R_NZ }, { "NORWAY", &R_5_60 }, { "POLAND", &R_PL },
	{ "PORTUGAL", &R_PT }, { "ROMANIA", &R_TBR21 },
	{ "SLOVAKIA", &R_TBR21 }, { "SLOVENIA", &R_TBR21 },
	{ "SPAIN", &R_ES }, { "SWEDEN", &R_SE },
	{ "SWITZERLAND", &R_5_60 }, { "UK", &R_TBR21 },
};

} // namespace

/* see national.h */
const Rules &rules(const char *name)
{
	if (!name)
		return R_NONE;
	for (const auto &c : COUNTRIES)
		if (!strcmp(c.name, name))
			return *c.rules;
	return R_NONE;
}

/* see national.h */
std::string CallAttempts::number_of(const char *dial)
{
	std::string n;
	for (const char *p = dial; p && *p && *p != ';'; p++) {
		char c = static_cast<char>(toupper(static_cast<unsigned char>(
			*p)));
		if ((c >= '0' && c <= '9') || c == '*' || c == '#' ||
		    c == '+' || (c >= 'A' && c <= 'D'))
			n += c;
	}
	return n;
}

/* see national.h */
CallAttempts::Entry *CallAttempts::find(const std::string &number,
					u64 now_ms, const Rules &r)
{
	for (auto it = v_.begin(); it != v_.end(); ++it) {
		if (it->number != number)
			continue;
		if (r.series_min && now_ms - it->first_ms >=
		    static_cast<u64>(r.series_min) * 60000) {
			v_.erase(it);
			return nullptr;
		}
		return &*it;
	}
	return nullptr;
}

/* see national.h */
CallAttempts::Verdict CallAttempts::verdict(const Entry &e, u64 now_ms,
					    const Rules &r)
{
	if (!e.failures)
		return Verdict::Ok;
	if (r.retry_max && e.failures >= r.retry_max)
		return Verdict::Blacklisted;
	u64 wait_s = e.failures <= r.retry_short ? r.retry_first_s :
						     r.retry_next_s;
	if (now_ms - e.last_ms < wait_s * 1000)
		return Verdict::Delayed;
	return Verdict::Ok;
}

/* see national.h */
CallAttempts::Verdict CallAttempts::check(const std::string &number,
					  u64 now_ms, const Rules &r)
{
	if (number.empty())
		return Verdict::Ok;
	const Entry *e = find(number, now_ms, r);
	return e ? verdict(*e, now_ms, r) : Verdict::Ok;
}

/* see national.h */
void CallAttempts::failed(const std::string &number, u64 now_ms,
			  const Rules &r)
{
	if (number.empty() || (!r.retry_first_s && !r.retry_next_s &&
			       !r.retry_max))
		return;
	Entry *e = find(number, now_ms, r);
	if (!e) {
		if (v_.size() >= MAX_NUMBERS)
			v_.erase(v_.begin());
		v_.push_back(Entry());
		e = &v_.back();
		e->number = number;
		e->first_ms = now_ms;
	}
	if (e->failures < 255)
		e->failures++;
	e->last_ms = now_ms;
}

/* see national.h */
void CallAttempts::succeeded(const std::string &number)
{
	v_.erase(std::remove_if(v_.begin(), v_.end(),
				[&number](const Entry &e) {
					return e.number == number;
				}),
		 v_.end());
}

/* see national.h */
std::vector<std::string> CallAttempts::listed(Verdict v, u64 now_ms,
					      const Rules &r)
{
	std::vector<std::string> out;
	for (size_t i = 0; i < v_.size();) {
		const Entry *e = find(v_[i].number, now_ms, r);
		if (!e)
			continue;       /* (its series ended: taken out) */
		if (verdict(*e, now_ms, r) == v)
			out.push_back(e->number);
		i++;
	}
	return out;
}

} // namespace national
} // namespace dcore
