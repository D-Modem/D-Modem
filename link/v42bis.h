/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v42bis.h - V.42bis data compression, one direction (an encoder or a
 *               decoder: each has its own dictionary)
 *
 *    The modem offers 2048 codewords and strings of up to 34 characters;
 *    XID can lower them (no less than 512 and 6).
 *
 */

#ifndef DMODEM_LINK_V42BIS_H
#define DMODEM_LINK_V42BIS_H


#include "dm_types.h"

namespace dlink {

enum {
	V42BIS_MAX_CODEWORDS = 2048,    /* N2 we offer */
	V42BIS_MAX_STRING = 34,         /* N7 we offer */
	V42BIS_STRING_ROOM = 250,       /* the largest N7 (6.4) that the
					   coder holds */
	V42BIS_MIN_CODEWORDS = 512,     /* P1's minimum and default (5.1) */
	V42BIS_MIN_STRING = 6,          /* P2's minimum and default (5.1) */
};

class V42bis {
public:
	V42bis() = default;
	/* the dictionary freed */
	~V42bis() { exit(); }
	V42bis(const V42bis &) = delete;
	V42bis &operator=(const V42bis &) = delete;

	/* N2 codewords and strings of up to N7 characters allocated; -1 if
	   out of range or no memory */
	s16 init(s32 dict_size, s32 max_string);
	/* smaller values from the remote (within what init allocated) */
	s16 config(s32 dict_size, s32 max_string);
	/* frees the dictionary (not ready() any more) */
	void exit();
	/* C-INIT (5.2): the initial state again, the output dropped */
	void c_init();
	/* init() was done */
	bool ready() const { return dict_ != nullptr; }

	/* one character in; then out() gives what it produced */
	s16 encode(u8 ch);
	s16 decode(u8 ch);
	/* the encoder: what it holds out (FLUSH); the decoder: the string so
	   far out, at the end of a frame */
	s16 flush_encoder();
	s16 flush_decoder();
	/* the output so far, up to n bytes */
	s16 out(u8 *buf, s16 n);
	/* output waiting */
	bool has_out() const { return olen_ > 0; }

	/* statistics: bits before and after (the encoder) */
	u32 raw_bits() const { return raw_bits_; }
	/* (see raw_bits()) */
	u32 cmp_bits() const { return cmp_bits_; }

private:
	enum Mode { TRANSPARENT, COMPRESSED };
	struct Node {
		u8 ch;
		u16 parent, child, next;
	};

	void dict_init();
	u16 match_char(u16 at, u8 ch) const;
	u16 add_char(u16 at, u8 ch);
	s16 send_string();
	s16 recv_data(u16 cw);
	s16 send_data(u16 cw);
	s16 test_mode();
	void send_cw(u16 cw);
	void align_bits();
	s16 send_bits();

	Mode mode_ = TRANSPARENT;
	bool escape_ = false;           /* decoder: after the escape char */
	u16 update_at_ = 0;
	u16 next_free_ = 0;
	u16 last_matched_ = 0;
	u16 last_added_ = 0;
	u16 cw_size_ = 0;
	u16 threshold_ = 0;
	u8 escape_char_ = 0;
	s16 max_string_ = 0;
	s32 dict_size_ = 0;
	Node *dict_ = nullptr;
	s16 bit_len_ = 0;
	u32 bit_data_ = 0;
	s16 flushed_len_ = 0;
	s16 str_len_ = 0;
	u8 str_data_[V42BIS_STRING_ROOM];
	/* the encoder's test of the compression ratio */
	u16 cmp_last_ = 0;
	u32 cmp_bits_ = 0, raw_bits_ = 0;
	/* output */
	s16 olen_ = 0, ohead_ = 0;
	u8 obuf_[1024];
};

} // namespace dlink

#endif
