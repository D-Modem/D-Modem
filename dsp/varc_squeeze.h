/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_squeeze.h - the compression of V.ARC's stream and the SQUEEZE
 *                     frames that agree on it (docs/varc-spec-details.md,
 *                     6.7 and 12): LZ (varc_lz.h), V.44 or V.42bis, the
 *                     best that both ends have, from an octet of the
 *                     stream that both ends know.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_SQUEEZE_H
#define DSP_VARC_SQUEEZE_H

#include <memory>
#include <vector>

#include "dm_types.h"

struct dp_varcz;

namespace dsp {
namespace varc {

/* the methods, a bit each */
const u8 Z_V42BIS = 1;
const u8 Z_V44 = 2;
const u8 Z_LZ = 4;
const u8 Z_ALL = Z_V42BIS | Z_V44 | Z_LZ;
/* the octets of a SQUEEZE body */
const size_t SQUEEZE_BODY = 19;

/* The name of method m ("LZ", "V.44", "V.42bis", "none"). */
const char *squeeze_name(u8 m);

/* One direction's coder: an encoder or a decoder of one method. */
class ZCoder {
public:
	/* (frees it) */
	virtual ~ZCoder() = default;
	/* n octets in: what comes out at the end of *out.  An encoder
	   gives all that the far end needs to read them.  False if a
	   decoder found an error. */
	virtual bool run(const u8 *in, size_t n, std::vector<u8> *out) = 0;
};

/* A coder of method m (Z_*), an encoder or a decoder; z gives V.42bis
   and V.44 (null: none).  Null if there is none. */
std::unique_ptr<ZCoder> make_coder(u8 m, bool encoder,
				   const struct dp_varcz *z);

/* One end's compression: the stream out, the stream in, and the
   SQUEEZE frames between the two ends. */
class Squeeze {
public:
	/* An end with methods can (Z_*); z gives V.42bis and V.44.  With
	   can 0 the end sends no SQUEEZE and ignores those that arrive. */
	void offer(u8 can, const struct dp_varcz *z);
	/* n octets of the stream: what the line carries for them, at the
	   end of *out (nothing while they wait for the far end). */
	void write(const u8 *in, size_t n, std::vector<u8> *out);
	/* n octets that the line delivered, in order: the stream, at the
	   end of *out. */
	void read(const u8 *in, size_t n, std::vector<u8> *out);
	/* The SQUEEZE body to send at now (samples at fs a second): true
	   if it is time, the body in *body. */
	bool say(u64 now, double fs, std::vector<u8> *body);
	/* A SQUEEZE body from the far end: what waited and can now go, at
	   the end of *out. */
	void hear(const u8 *body, size_t n, std::vector<u8> *out);
	/* The methods in use, out and in (0 for none). */
	u8 method_out() const;
	/* (see method_out()) */
	u8 method_in() const { return has_theirs_ ? theirs_ : 0; }
	/* True if the far end's stream cannot be read. */
	bool broken() const { return broken_; }
	/* The octets that wait for the far end. */
	size_t held() const { return held_.size(); }

	/* The octets before and after, each way, since compression
	   began. */
	u64 plain_out = 0, coded_out = 0, plain_in = 0, coded_in = 0;

private:
	void code(const u8 *in, size_t n, std::vector<u8> *out);

	u8 can_ = 0;
	const struct dp_varcz *z_ = nullptr;
	bool heard_can_ = false;
	/* out: the octets given to the line, the method and its first
	   octet, the far end knows it */
	u64 put_ = 0;
	bool has_mine_ = false;
	u8 mine_ = 0;
	u64 mine_at_ = 0;
	bool agreed_ = false;
	std::vector<u8> held_;
	std::unique_ptr<ZCoder> coder_;
	/* in */
	u64 got_ = 0;
	bool has_theirs_ = false;
	u8 theirs_ = 0;
	u64 theirs_at_ = 0;
	std::unique_ptr<ZCoder> uncoder_;
	bool broken_ = false;
	/* the frame */
	bool owed_ = false, said_ = false;
	u64 said_at_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_SQUEEZE_H */
