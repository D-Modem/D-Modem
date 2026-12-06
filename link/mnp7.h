/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    mnp7.h - MNP 7 data compression (Enhanced Data Compression), one
 *             direction (an encoder or a decoder), as the Microcom
 *             QX/12K firmware (rev 1.3) has it: docs/proprietary/mnp/mnp7.md
 *
 *    One adaptive binary Huffman tree for each previous character (a
 *    first-order Markov model), all from one pool of 1000 nodes.  A
 *    character that its tree does not have yet goes as the escape of
 *    the tree and 8 literal bits; after three equal characters a 4-bit
 *    count follows.  The codes fill each octet from its least
 *    significant bit, and the stream goes on from one LT frame to the
 *    next.  The model keeps the firmware's node addresses, so that its
 *    output is the firmware's, bit for bit.
 *
 */

#ifndef DMODEM_LINK_MNP7_H
#define DMODEM_LINK_MNP7_H


#include <new>

#include "dm_types.h"

namespace dlink {

class Mnp7 {
public:
	/* a new stream: no trees, all nodes free, no run, no bits */
	void init();
	/* (no tables to allocate) */
	bool ready() const { return true; }

	/* one character in; then out() gives what it produced */
	s16 encode(u8 ch);
	s16 decode(u8 ch);
	/* the encoder: the count held, the escape and the sync mark (only
	   when there is something to flush); the decoder: nothing (the
	   stream goes on over the frames) */
	s16 flush_encoder();
	/* (see flush_encoder()) */
	s16 flush_decoder() { return 0; }
	/* the output so far, up to n octets */
	s16 out(u8 *buf, s16 n);

	/* the nodes of the pool (the firmware's) */
	static const s16 NODES = 1000;

private:
	/* a node: the sibling list (prev, next), the parent, two entries
	   (value: 0x100 + the character for a leaf, a node's address, 0
	   for none; weight); a free node's prev is the next free one */
	struct Node {
		u16 prev, next, parent;
		u16 v[2], w[2];
	};

	static u16 addr(s16 i);
	static s16 index(u16 a);
	Node &node(u16 a);
	bool is_node(u16 a) const;
	/* the entry of p that holds the value c (0 or 1) */
	static s16 slot(const Node &p, u16 c) { return p.v[0] == c ? 0 : 1; }
	void set_parent(u16 v, u16 parent);
	void clear(Node &n);
	void new_tree(u8 c);
	void add(u16 last, u8 c);
	void update(u16 x, s16 k);
	void node_order(u16 x);
	void free_tree(s16 ctx);
	void rescale_all();
	void rescale_tree(s16 ctx);
	void swap_entries(u16 x, s16 kx, u16 p, s16 kp);
	void reclaim();
	u16 last_node(u16 root);

	void bit(s16 b);
	void bits(u32 v, s16 n);
	void path(u16 x);
	void literal(u8 c);
	void escape(u16 x);
	void put(u8 c);
	void flush();
	void out_char(u8 ch, s16 n);
	s16 dec_char(u8 c);
	s16 dec_leaf(s16 k);
	s16 dec_literal();

	/* the pool, a node at each node's address less the first node's
	   (0xA214): ARENA octets */
	static const s32 ARENA = 14228;
	alignas(Node) u8 arena_[ARENA];
	u16 free_ = 0;
	/* the root of each previous character's tree (0: none) */
	u16 tab_[256];
	/* the previous character, the tree the last reclaim removed */
	u8 ctx_ = 0, reclaim_ctx_ = 0;
	/* the encoder: the last character, the run, the bits of the
	   octet being filled */
	u8 last_ = 0;
	s16 run_ = 0;
	u32 acc_ = 0;
	s16 nbits_ = 0;
	/* the decoder: its state, the node, the literal or count, its
	   bits, the run */
	s16 state_ = 0;
	u16 cur_ = 0;
	u8 lit_ = 0;
	s16 n_ = 0, drun_ = 0;
	/* output */
	s16 olen_ = 0, ohead_ = 0;
	u8 obuf_[2048];
};

} // namespace dlink

#endif
