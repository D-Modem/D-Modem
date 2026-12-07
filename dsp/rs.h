/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rs.h - a Reed-Solomon code over GF(2^8): the field of x^8 + x^4 +
 *           x^3 + x^2 + 1 and the generator prod (x - a^i), i = 0 ..
 *           2t - 1, of G.975's RS(255,239), shortened to n octets (V.cvm's
 *           inner code, docs/specs/v_cvm.pdf Annex C)
 *
 *    A codeword is its k information octets then its n - k check octets,
 *    the first octet the highest order coefficient.  The decoder
 *    corrects v errors and e erasures where 2v + e <= n - k.
 *
 */

#ifndef DSP_RS_H
#define DSP_RS_H


#include "dm_types.h"

namespace dsp {

class ReedSolomon {
public:
	enum { MAX_N = 255, MAX_CHECK = 254 };

	/* n octets a codeword, k of them information: 0, or -1 */
	s16 init(s16 n, s16 k);
	/* (see init()) */
	s16 n() const { return n_; }
	/* (see init()) */
	s16 k() const { return k_; }

	/* the codeword of k octets (cw may be msg): its n octets */
	void encode(const u8 *msg, u8 *cw) const;
	/* the codeword corrected in place, erased[i] (or none) the octets
	   known to be unreliable: the octets corrected, or -1 if it could
	   not be (cw is then as it came) */
	s16 decode(u8 *cw, const u8 *erased = nullptr) const;

private:
	/* a times b in the field */
	u8 mul(u8 a, u8 b) const
	{
		return a && b ? exp_[log_[a] + log_[b]] : 0;
	}

	s16 n_ = 0, k_ = 0, nc_ = 0;    /* nc_ check octets, 2t */
	u8 gen_[MAX_CHECK + 1] = {};            /* the generator, x^nc_ first */
	u8 exp_[512] = {};
	s16 log_[256] = {};
};

} // namespace dsp

#endif /* DSP_RS_H */
