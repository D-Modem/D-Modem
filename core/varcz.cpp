/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varcz.cpp - the core's V.42bis and V.44 for a V.ARC call's stream
 *                (varcz.h)
 *
 */

#include "varcz.h"

#include <new>

#include <modem_defs.h>

#include "dm_types.h"
#include "v42bis.h"
#include "v44.h"

namespace dcore {

namespace {

/* the parameters of V.ARC's coders */
const s32 V42BIS_N2 = 2048, V42BIS_N7 = 250;
const s32 V44_N2 = 2048, V44_N7 = 255, V44_N8 = 3 * V44_N2;

/* one coder: V.42bis or V.44, an encoder or a decoder */
struct Coder {
	int method = 0;
	bool encoder = false;
	dlink::V42bis v42bis;
	dlink::V44 v44;
};

/* all the output of c to put() */
template <class C>
void drain(C *c, void (*put)(void *, const unsigned char *, int), void *ctx)
{
	u8 buf[256];
	while (c->has_out()) {
		s16 n = c->out(buf, static_cast<s16>(sizeof(buf)));
		if (n <= 0)
			break;
		put(ctx, buf, n);
	}
}

/* n octets through c */
template <class C>
int run_one(C *c, bool encoder, const unsigned char *in, int n,
	    void (*put)(void *, const unsigned char *, int), void *ctx)
{
	for (int i = 0; i < n; i++) {
		if (encoder) {
			c->encode(in[i]);
		} else if (c->decode(in[i]) < 0) {
			return -1;
		}
		drain(c, put, ctx);
	}
	if (encoder) {
		c->flush_encoder();
		drain(c, put, ctx);
	}
	return 0;
}

/* See struct dp_varcz. */
void *coder_open(int method, int encode)
{
	auto *c = new (std::nothrow) Coder;
	if (!c)
		return nullptr;
	c->method = method;
	c->encoder = encode != 0;
	bool ok = false;
	if (method == 1)
		ok = c->v42bis.init(V42BIS_N2, V42BIS_N7) == 0;
	else if (method == 2)
		ok = c->v44.init(V44_N2, V44_N7, V44_N8) == 0 &&
			c->v44.config(V44_N2, V44_N7, V44_N8) == 0;
	if (!ok) {
		delete c;
		return nullptr;
	}
	return c;
}

/* See struct dp_varcz. */
int coder_run(void *coder, const unsigned char *in, int n,
	      void (*put)(void *ctx, const unsigned char *p, int n), void *ctx)
{
	auto *c = static_cast<Coder *>(coder);
	if (c->method == 1)
		return run_one(&c->v42bis, c->encoder, in, n, put, ctx);
	return run_one(&c->v44, c->encoder, in, n, put, ctx);
}

/* See struct dp_varcz. */
void coder_close(void *coder)
{
	delete static_cast<Coder *>(coder);
}

} // namespace

/* See varcz.h. */
void varcz_coders(struct dp_varcz *z)
{
	z->open = coder_open;
	z->run = coder_run;
	z->close = coder_close;
}

} // namespace dcore
