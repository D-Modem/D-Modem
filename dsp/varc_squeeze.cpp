/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_squeeze.cpp - the compression of V.ARC's stream (varc_squeeze.h,
 *                       docs/varc-spec-details.md, 6.7 and 12)
 *
 */

#include "varc_squeeze.h"

#include <algorithm>

#include "modem_defs.h"
#include "varc_lz.h"

namespace dsp {
namespace varc {

namespace {

const u8 VERSION = 1;
const u64 NOWHERE = ~0ull;

/* LZ's encoder as a coder */
class LzOut : public ZCoder {
public:
	/* See ZCoder. */
	bool run(const u8 *in, size_t n, std::vector<u8> *out) override
	{
		lz_.encode(in, n, out);
		return true;
	}

private:
	LzEncoder lz_;
};

/* LZ's decoder as a coder */
class LzIn : public ZCoder {
public:
	/* See ZCoder. */
	bool run(const u8 *in, size_t n, std::vector<u8> *out) override
	{
		return lz_.decode(in, n, out);
	}

private:
	LzDecoder lz_;
};

/* a coder of the core (V.42bis, V.44) as a coder */
class CoreCoder : public ZCoder {
public:
	/* The coder c of z. */
	CoreCoder(const struct dp_varcz *z, void *c) : z_(z), c_(c) {}
	/* (frees it) */
	~CoreCoder() override { z_->close(c_); }
	/* See ZCoder. */
	bool run(const u8 *in, size_t n, std::vector<u8> *out) override
	{
		return z_->run(c_, in, static_cast<int>(n), put, out) == 0;
	}

private:
	/* what the core's coder gives, at the end of ctx's vector */
	static void put(void *ctx, const unsigned char *p, int n)
	{
		auto *out = static_cast<std::vector<u8> *>(ctx);
		out->insert(out->end(), p, p + n);
	}

	const struct dp_varcz *z_;
	void *c_;
};

/* the best of the methods in can */
u8 best(u8 can)
{
	for (u8 m : { Z_LZ, Z_V44, Z_V42BIS })
		if (can & m)
			return m;
	return 0;
}

/* v as 8 octets, the lowest first */
void put_u64(u64 v, std::vector<u8> *out)
{
	for (s32 i = 0; i < 8; i++)
		out->push_back(static_cast<u8>(v >> (8 * i)));
}

/* (see put_u64()) */
u64 get_u64(const u8 *p)
{
	u64 v = 0;
	for (s32 i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

} // namespace

/* See varc_squeeze.h. */
const char *squeeze_name(u8 m)
{
	switch (m) {
	case Z_LZ:
		return "LZ";
	case Z_V44:
		return "V.44";
	case Z_V42BIS:
		return "V.42bis";
	default:
		return "none";
	}
}

/* See varc_squeeze.h. */
std::unique_ptr<ZCoder> make_coder(u8 m, bool encoder,
				   const struct dp_varcz *z)
{
	if (m == Z_LZ) {
		if (encoder)
			return std::make_unique<LzOut>();
		return std::make_unique<LzIn>();
	}
	if ((m != Z_V42BIS && m != Z_V44) || !z || !(z->methods & m) ||
	    !z->open)
		return nullptr;
	void *c = z->open(m, encoder ? 1 : 0);
	if (!c)
		return nullptr;
	return std::make_unique<CoreCoder>(z, c);
}

/* See varc_squeeze.h. */
void Squeeze::offer(u8 can, const struct dp_varcz *z)
{
	if (has_mine_ || has_theirs_)
		return;
	z_ = z;
	can_ = can & Z_ALL;
	/* only the methods that this end can make a coder of */
	if (!z || !z->open)
		can_ &= Z_LZ;
	else
		can_ &= static_cast<u8>(z->methods | Z_LZ);
}

/* See varc_squeeze.h. */
u8 Squeeze::method_out() const
{
	return has_mine_ && agreed_ ? mine_ : 0;
}

/* See varc_squeeze.h. */
void Squeeze::write(const u8 *in, size_t n, std::vector<u8> *out)
{
	if (!has_mine_) {
		put_ += n;
		out->insert(out->end(), in, in + n);
	} else if (!agreed_) {
		held_.insert(held_.end(), in, in + n);
	} else {
		code(in, n, out);
	}
}

/* n octets through this end's coder */
void Squeeze::code(const u8 *in, size_t n, std::vector<u8> *out)
{
	size_t before = out->size();
	if (coder_ && n > 0)
		coder_->run(in, n, out);
	size_t made = out->size() - before;
	plain_out += n;
	coded_out += made;
	put_ += made;
}

/* See varc_squeeze.h. */
void Squeeze::read(const u8 *in, size_t n, std::vector<u8> *out)
{
	if (n == 0 || broken_)
		return;
	u64 from = got_;
	got_ += n;
	if (!has_theirs_) {
		out->insert(out->end(), in, in + n);
		return;
	}
	/* up to the far end's first coded octet the stream is as it was
	   written */
	size_t plain = theirs_at_ > from ?
		static_cast<size_t>(std::min<u64>(theirs_at_ - from, n)) : 0;
	out->insert(out->end(), in, in + plain);
	if (plain == n)
		return;
	size_t before = out->size();
	bool ok = uncoder_ && uncoder_->run(in + plain, n - plain, out);
	if (!ok) {
		broken_ = true;
		out->resize(before);
	}
	coded_in += n - plain;
	plain_in += out->size() - before;
}

/* See varc_squeeze.h. */
bool Squeeze::say(u64 now, double fs, std::vector<u8> *body)
{
	if (can_ == 0)
		return false;
	double since = said_ ? static_cast<double>(now - said_at_) : 1e300;
	/* the far end is asked for half a minute at most */
	bool unanswered = !heard_can_ && static_cast<double>(now) < 30 * fs;
	bool waiting = has_mine_ && !agreed_;
	bool due = (unanswered || waiting) && since > 0.25 * fs;
	/* something new at once, but not twice in a tenth of a second */
	bool owed = owed_ && since > 0.1 * fs;
	if (!due && !owed)
		return false;
	/* still waiting with nothing new: Heard all ones, which the far
	   end answers (12.1, rule 5) with its Heard, in case its answer
	   was lost; a frame that is not numbered is not sent again */
	bool ask = !owed && waiting;
	owed_ = false;
	said_ = true;
	said_at_ = now;
	body->assign({ VERSION, can_, has_mine_ ? mine_ : u8(0) });
	put_u64(has_mine_ ? mine_at_ : NOWHERE, body);
	put_u64(has_theirs_ && !ask ? theirs_at_ : NOWHERE, body);
	return true;
}

/* See varc_squeeze.h. */
void Squeeze::hear(const u8 *body, size_t n, std::vector<u8> *out)
{
	if (can_ == 0 || n < SQUEEZE_BODY || body[0] != VERSION)
		return;
	u8 can = body[1] & Z_ALL, method = body[2];
	u64 at = get_u64(body + 3), heard = get_u64(body + 11);
	if (!heard_can_) {
		heard_can_ = true;
		owed_ = true;
		/* this end's stream changes here, to the best that both
		   have */
		u8 m = best(can_ & can);
		std::unique_ptr<ZCoder> c = make_coder(m, true, z_);
		if (c) {
			has_mine_ = true;
			mine_ = m;
			mine_at_ = put_;
			coder_ = std::move(c);
		}
	}
	bool single = method && !(method & (method - 1));
	if (at != NOWHERE && !has_theirs_ && (method & can_) && single) {
		/* none of the far end's coded octets may have arrived yet */
		if (at >= got_) {
			uncoder_ = make_coder(method, false, z_);
			has_theirs_ = true;
			theirs_ = method;
			theirs_at_ = at;
		} else {
			broken_ = true;
		}
		owed_ = true;
	}
	/* the far end does not yet know that this end knows */
	if (at != NOWHERE && has_theirs_ && theirs_at_ == at &&
	    heard == NOWHERE)
		owed_ = true;
	if (has_mine_ && !agreed_ && heard == mine_at_) {
		agreed_ = true;
		std::vector<u8> held;
		held.swap(held_);
		code(held.data(), held.size(), out);
	}
}

} // namespace varc
} // namespace dsp
