/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    mnp7.cpp - MNP 7 data compression (see mnp7.h).  Each routine
 *               names the routine of the QX/12K's ROM (U18) it does.
 *
 */

#include <cstring>

#include "dm_types.h"
#include "mnp7.h"

namespace dlink {

/* a leaf's value: 0x100 + the character (its high octet 1) */
static const u16 LEAF = 0x100;
/* the first node's address; nodes in its page; in each page after */
static const u16 POOL = 0xA214;
static const s16 FIRST_PAGE = 16;
static const s16 PER_PAGE = 18;
static const s16 NODE_SIZE = 14;
/* a root weight from which all trees are rescaled */
static const u16 MAX_WEIGHT = 0x2000;
/* the run: the count goes after this many equal characters; a count
   of 15 says that another follows */
static const s16 RUN = 3;
static const s16 RUN_MAX = 15;

/* the decoder's states (0x9886) */
static const s16 D_START = 0, D_LITERAL = 2, D_TREE = 4, D_FF = 6,
		 D_LAST = 8, D_COUNT = 10;

/* is v a leaf */
static bool leaf(u16 v)
{
	return v >> 8 == 1;
}

/* node i's address: 14 octets each, none across a 256-octet page
   (0x8FD7) */
u16 Mnp7::addr(s16 i)
{
	if (i < FIRST_PAGE)
		return static_cast<u16>(POOL + i * NODE_SIZE);
	i = static_cast<s16>(i - FIRST_PAGE);
	return static_cast<u16>(0xA300 + (i / PER_PAGE) * 0x100 +
				(i % PER_PAGE) * NODE_SIZE);
}

/* the octets from the first node's address to the end of the last
   node */
static constexpr s32 SPAN = 0xA300 + ((Mnp7::NODES - FIRST_PAGE - 1) /
			PER_PAGE) * 0x100 + ((Mnp7::NODES - FIRST_PAGE - 1) %
			PER_PAGE) * NODE_SIZE + NODE_SIZE - POOL;

/* the node index of each even address from the first node's address
   (-1: no node there), made by the compiler */
struct IndexTable {
	s16 t[SPAN / 2];

	/* every entry -1, then each node's address (as addr()) set */
	constexpr IndexTable() : t()
	{
		for (s32 i = 0; i < SPAN / 2; i++)
			t[i] = -1;
		for (s32 i = 0; i < Mnp7::NODES; i++) {
			s32 a = i < FIRST_PAGE ? POOL + i * NODE_SIZE :
				0xA300 + (i - FIRST_PAGE) / PER_PAGE * 0x100 +
				(i - FIRST_PAGE) % PER_PAGE * NODE_SIZE;
			t[(a - POOL) / 2] = static_cast<s16>(i);
		}
	}
};
static constexpr IndexTable INDEX{};

/* the node at address a (the inverse of addr()), -1 if none */
s16 Mnp7::index(u16 a)
{
	const s32 off = static_cast<s32>(a) - POOL;
	if (off < 0 || off >= SPAN || (off & 1))
		return -1;
	return INDEX.t[off / 2];
}

static_assert(SPAN == 14228, "Mnp7::ARENA is the pool's span");

/* the node at address a, which is a node's address */
Mnp7::Node &Mnp7::node(u16 a)
{
	return *std::launder(reinterpret_cast<Node *>(arena_ + (a - POOL)));
}

/* is a a node's address (not a leaf, none, or the ROM's) */
bool Mnp7::is_node(u16 a) const
{
	return index(a) >= 0;
}

/* a pointer entry's node gets parent (the ROM writes to its ROM for
   any other value: no effect) */
void Mnp7::set_parent(u16 v, u16 parent)
{
	if (!leaf(v) && is_node(v))
		node(v).parent = parent;
}

/* a node's octets +2 to +13 cleared (prev, the free link, kept) */
void Mnp7::clear(Node &n)
{
	n.next = n.parent = 0;
	n.v[0] = n.v[1] = n.w[0] = n.w[1] = 0;
}

/* a new stream: the free list from the last node down (0x8FD7), no
   trees, the state cleared (0x1C4F, 0x1C7E) */
void Mnp7::init()
{
	u16 prev = 0;
	for (s16 i = 0; i < NODES; i++) {
		Node &n = *new (arena_ + (addr(i) - POOL)) Node;
		clear(n);
		n.prev = prev;
		prev = addr(i);
	}
	free_ = prev;
	memset(tab_, 0, sizeof(tab_));
	ctx_ = reclaim_ctx_ = last_ = 0;
	run_ = 0;
	acc_ = 0;
	nbits_ = 0;
	state_ = D_START;
	cur_ = 0;
	lit_ = 0;
	n_ = drun_ = 0;
	olen_ = ohead_ = 0;
}

/* the previous character's first tree: a root with c (weight 1) and
   an empty entry (0x91A7); none when no node is free */
void Mnp7::new_tree(u8 c)
{
	if (!free_)
		return;
	Node &n = node(free_);
	tab_[ctx_] = free_;
	free_ = n.prev;
	n.prev = 0;
	clear(n);
	n.v[0] = static_cast<u16>(LEAF | c);
	n.w[0] = 1;
}

/* c into the last node's entry 1: there if it is not a leaf (weight
   1), else that leaf and c into a new node after it (0x91DF) */
void Mnp7::add(u16 last, u8 c)
{
	Node &l = node(last);
	if (!leaf(l.v[1])) {
		l.v[1] = static_cast<u16>(LEAF | c);
		l.w[1] = 1;
		return;
	}
	if (!free_)
		return;
	const u16 a = free_;
	Node &n = node(a);
	free_ = n.prev;
	l.next = a;
	const u16 oldv = l.v[1], oldw = l.w[1];
	l.v[1] = a;
	n.prev = last;
	n.next = 0;
	n.parent = last;
	n.v[0] = oldv;
	n.w[0] = oldw;
	n.v[1] = static_cast<u16>(LEAF | c);
	n.w[1] = 0;
	update(a, 1);
}

/* entry k of node x once more: up the sibling list past the entries
   with less weight, then the same for each parent's entry; at the
   root, all trees rescaled if a weight reached 0x2000, else x's two
   entries in order (0x9249) */
void Mnp7::update(u16 x, s16 k)
{
	u16 cur = x;
	s16 ent = k;
	for (;;) {
		node(cur).w[ent]++;
		const u16 w = node(cur).w[ent];
		for (;;) {
			Node &c = node(cur);
			if (!c.prev)
				break;
			Node &p = node(c.prev);
			s16 j;
			if (p.w[0] < w)
				j = 0;
			else if (p.w[1] < w)
				j = 1;
			else
				break;
			set_parent(p.v[j], cur);
			set_parent(c.v[ent], c.prev);
			const u16 v = p.v[j], pw = p.w[j];
			p.v[j] = c.v[ent];
			p.w[j] = c.w[ent];
			c.v[ent] = v;
			c.w[ent] = pw;
			cur = c.prev;
			ent = j;
		}
		const Node &c = node(cur);
		if (!c.prev || !c.parent) {
			if (c.w[0] >= MAX_WEIGHT || c.w[1] >= MAX_WEIGHT)
				rescale_all();
			else
				node_order(x);
			return;
		}
		const u16 par = c.parent;
		ent = slot(node(par), cur);
		cur = par;
	}
}

/* x's entry with the larger weight first (0x9307) */
void Mnp7::node_order(u16 x)
{
	Node &n = node(x);
	if (n.w[0] < n.w[1]) {
		u16 t = n.v[0];
		n.v[0] = n.v[1];
		n.v[1] = t;
		t = n.w[0];
		n.w[0] = n.w[1];
		n.w[1] = t;
	}
}

/* the tree of ctx back to the free list, from its root (0x9628) */
void Mnp7::free_tree(s16 ctx)
{
	u16 a = tab_[ctx];
	tab_[ctx] = 0;
	while (a) {
		Node &n = node(a);
		const u16 nxt = n.next;
		n.prev = free_;
		free_ = a;
		clear(n);
		a = nxt;
	}
}

/* each tree rescaled, from the previous character 255 down (0x932E) */
void Mnp7::rescale_all()
{
	for (s16 ctx = 255; ctx >= 0; ctx--)
		if (tab_[ctx])
			rescale_tree(ctx);
}

/* the last node of the list from root */
u16 Mnp7::last_node(u16 root)
{
	u16 a = root;
	while (node(a).next)
		a = node(a).next;
	return a;
}

/* one tree: from the last node up, each leaf's weight halved, each
   node's sum to its parent's entry, a node with an entry of weight 0
   removed; then the sibling order again, by passes until one swaps
   nothing (0x9355 to 0x9625) */
void Mnp7::rescale_tree(s16 ctx)
{
	u16 last = last_node(tab_[ctx]);
	u16 x = last;
	u16 sum = 0;
	while (x) {
		Node &n = node(x);
		const u16 pprev = n.prev, nnext = n.next, par = n.parent;
		for (s16 k = 0; k < 2; k++)
			if (leaf(n.v[k]))
				n.w[k] >>= 1;
		const u16 s = static_cast<u16>(n.w[0] + n.w[1]);
		sum = s;
		s16 pe = 0;
		if (par) {
			Node &p = node(par);
			pe = slot(p, x);
			p.w[pe] = s;
		} else if (s == 0) {
			free_tree(ctx);
			return;
		}
		s16 surv;
		if (n.w[0] == 0)
			surv = 1;
		else if (n.w[1] == 0)
			surv = 0;
		else {
			x = pprev;
			continue;
		}
		if (s == 0)
			node(par).v[pe] = 0;
		else if (par) {
			node(par).v[pe] = n.v[surv];
			set_parent(n.v[surv], par);
		} else if (nnext)
			set_parent(n.v[surv], par);
		else {
			/* the root alone: the entry of weight 0 emptied */
			n.v[1 - surv] = 0;
			node_order(last);
			return;
		}
		if (nnext)
			node(nnext).prev = pprev;
		else
			last = pprev;
		if (pprev)
			node(pprev).next = nnext;
		else
			tab_[ctx] = nnext;
		n.prev = free_;
		free_ = x;
		clear(n);
		x = pprev;
	}
	if (sum == 0) {
		free_tree(ctx);
		return;
	}
	bool swapped;
	do {
		swapped = false;
		x = last;
		for (;;) {
			Node &n = node(x);
			const u16 p = n.prev;
			if (!p)
				break;
			Node &pn = node(p);
			/* x's larger entry (equal: entry 1), p's smaller
			   (equal: entry 0) */
			s16 kx = n.w[1] < n.w[0] ? 0 : 1;
			s16 kp = pn.w[1] < pn.w[0] ? 1 : 0;
			if (pn.w[kp] < n.w[kx]) {
				swapped = true;
				swap_entries(x, kx, p, kp);
				kx = static_cast<s16>(1 - kx);
				kp = static_cast<s16>(1 - kp);
				if (pn.w[kp] < n.w[kx])
					swap_entries(x, kx, p, kp);
			}
			if (swapped) {
				/* the parents' weights again (the ROM does
				   p's only when its parent is before it) */
				Node &q = node(n.parent);
				q.w[slot(q, x)] =
					static_cast<u16>(n.w[0] + n.w[1]);
				if (pn.prev && pn.prev == pn.parent) {
					Node &r = node(pn.parent);
					r.w[slot(r, p)] = static_cast<u16>(
						pn.w[0] + pn.w[1]);
				}
			}
			x = p;
		}
	} while (swapped);
	node_order(last);
}

/* entry kx of x and entry kp of p swapped, their nodes' parents set
   (0x952A) */
void Mnp7::swap_entries(u16 x, s16 kx, u16 p, s16 kp)
{
	Node &n = node(x), &pn = node(p);
	set_parent(n.v[kx], p);
	set_parent(pn.v[kp], x);
	u16 t = n.v[kx];
	n.v[kx] = pn.v[kp];
	pn.v[kp] = t;
	t = n.w[kx];
	n.w[kx] = pn.w[kp];
	pn.w[kp] = t;
}

/* no node free: all trees rescaled, then trees removed in turn after
   the last one removed until a node is free (0x965B) */
void Mnp7::reclaim()
{
	rescale_all();
	while (!free_) {
		u8 c = reclaim_ctx_;
		do
			c++;
		while (!tab_[c]);
		reclaim_ctx_ = c;
		free_tree(c);
	}
}

/*
 *    the encoder
 *
 */

/* one bit out, from each octet's least significant bit (0x976F) */
void Mnp7::bit(s16 b)
{
	bits(static_cast<u32>(b & 1), 1);
}

/* n bits of v out (n at most 24), the least significant first */
void Mnp7::bits(u32 v, s16 n)
{
	acc_ |= (v & ((1u << n) - 1)) << nbits_;
	nbits_ = static_cast<s16>(nbits_ + n);
	while (nbits_ >= 8) {
		out_char(static_cast<u8>(acc_), 1);
		acc_ >>= 8;
		nbits_ = static_cast<s16>(nbits_ - 8);
	}
}

/* the path from the root to node x: 0 for entry 0, 1 for entry 1
   (0x9819); up to 24 levels as one word (the root's bit in bit 0),
   deeper ones bit by bit */
void Mnp7::path(u16 x)
{
	u32 w = 0;
	s16 n = 0;
	u16 a = x;
	for (u16 par; (par = node(a).parent) && n < 24; a = par) {
		w = w << 1 | (node(par).v[0] == a ? 0 : 1);
		n++;
	}
	if (!node(a).parent) {
		if (n)
			bits(w, n);
		return;
	}
	u8 b[NODES];
	n = 0;
	a = x;
	while (node(a).parent && n < NODES) {
		const Node &p = node(node(a).parent);
		b[n++] = p.v[0] == a ? 0 : 1;
		a = node(a).parent;
	}
	while (n > 0)
		bit(b[--n]);
}

/* a literal: 8 bits, then a 0 after 0xFF (0x9859) */
void Mnp7::literal(u8 c)
{
	bits(c, 8);
	if (c == 0xFF)
		bit(0);
}

/* the escape at the last node x: 1 if its entry 1 is empty, else the
   path to x, 1, and bit 0 of entry 1's high octet (0x97E7) */
void Mnp7::escape(u16 x)
{
	const Node &n = node(x);
	if (!(n.v[1] >> 8)) {
		bit(1);
		return;
	}
	path(x);
	bit(1);
	bit(n.v[1] >> 8 & 1);
}

/* c in the previous character's tree: its code (and the tree
   updated), or the escape and c as a literal (and c added); a literal
   alone (and a new tree) if there is no tree (0x96FE) */
void Mnp7::put(u8 c)
{
	const u16 root = tab_[ctx_];
	if (!root) {
		literal(c);
		new_tree(c);
		ctx_ = c;
		return;
	}
	const u16 want = static_cast<u16>(LEAF | c);
	u16 a = root, last = root;
	while (a) {
		const Node &n = node(a);
		for (s16 k = 0; k < 2; k++)
			if (n.v[k] == want) {
				/* the path, k, and a 0 after entry 1 of the
				   last node (0x97FA) */
				path(a);
				bit(k);
				if (k == 1 && !n.next)
					bit(0);
				update(a, k);
				ctx_ = c;
				return;
			}
		last = a;
		a = n.next;
	}
	escape(last);
	literal(c);
	add(last, c);
	ctx_ = c;
}

/* the flush (0x979A): a count held; then, if there is something, the
   tree's escape and 1s to the octet's end and one more octet of 1s
   (the decoder's literal 0xFF and a 1: the sync mark) */
void Mnp7::flush()
{
	if (run_ >= RUN) {
		bits(static_cast<u32>(run_ - RUN), 4);
		run_ = 0;
	}
	if (!nbits_ && !run_)
		return;
	run_ = 0;
	if (tab_[ctx_])
		escape(last_node(tab_[ctx_]));
	bits(0xFFFF, static_cast<s16>(16 - nbits_));
}

/* the encoder: when no node is free, the flush and the reclaim first
   (0x1D44); the first three of a run as characters, the rest counted
   (a count when another comes, or at 15 more) (0x96C0) */
s16 Mnp7::encode(u8 ch)
{
	if (!free_) {
		if (run_ || nbits_)
			flush();
		reclaim();
	}
	if (ch == last_) {
		run_++;
		if (run_ > RUN) {
			if (run_ - RUN == RUN_MAX) {
				run_ = RUN;
				bits(RUN_MAX, 4);
			}
			return 0;
		}
	} else {
		if (run_ >= RUN) {
			bits(static_cast<u32>(run_ - RUN), 4);
			run_ = 0;
		}
		run_ = 1;
		last_ = ch;
	}
	put(ch);
	return 0;
}

/* the encoder's flush (when the DTE has nothing more) */
s16 Mnp7::flush_encoder()
{
	if (!free_) {
		if (run_ || nbits_)
			flush();
		reclaim();
	}
	flush();
	return 0;
}

/*
 *    the decoder
 *
 */

/* a character to the output; after three equal ones, a count is next
   (0x9920) */
s16 Mnp7::dec_char(u8 c)
{
	out_char(c, 1);
	if (c == ctx_) {
		if (!drun_) {
			drun_ = 1;
			return D_START;
		}
		if (++drun_ == RUN) {
			n_ = 0;
			return D_COUNT;
		}
		return D_START;
	}
	ctx_ = c;
	drun_ = 1;
	return D_START;
}

/* entry k of the current node, a leaf: the tree updated (0x997A) */
s16 Mnp7::dec_leaf(s16 k)
{
	const u8 c = static_cast<u8>(node(cur_).v[k]);
	update(cur_, k);
	return dec_char(c);
}

/* a literal: added at the node of the escape, or a new tree (0x990D) */
s16 Mnp7::dec_literal()
{
	if (cur_)
		add(cur_, lit_);
	else
		new_tree(lit_);
	return dec_char(lit_);
}

/* the decoder: the octet's bits, the least significant first (0x9874);
   the sync mark drops the rest of its octet and, if no node is free,
   reclaims (0x9961) */
s16 Mnp7::decode(u8 ch)
{
	for (s16 i = 0; i < 8; i++) {
		const s16 b = ch >> i & 1;
		s16 s = state_;
		if (s == D_START) {
			cur_ = tab_[ctx_];
			s = cur_ ? D_TREE : D_LITERAL;
			n_ = 0;
		}
		switch (s) {
		case D_LITERAL:
			lit_ = static_cast<u8>(lit_ >> 1 | b << 7);
			if (n_ == 7)
				s = lit_ == 0xFF ? D_FF : dec_literal();
			else
				n_++;
			break;
		case D_TREE: {
			const Node &n = node(cur_);
			const u16 v = n.v[b];
			if (leaf(v))
				s = b == 0 || n.next ? dec_leaf(b) : D_LAST;
			else if (!(v >> 8)) {
				s = D_LITERAL;          /* escape */
				n_ = 0;
			} else
				cur_ = v;
			break;
		}
		case D_FF:
			if (b) {
				drun_ = 0;
				if (!free_)
					reclaim();
				state_ = D_START;
				return 0;
			}
			s = dec_literal();
			break;
		case D_LAST:
			if (b) {
				s = D_LITERAL;          /* escape */
				n_ = 0;
			} else
				s = dec_leaf(1);
			break;
		case D_COUNT:
			lit_ = static_cast<u8>(lit_ >> 1 | b << 7);
			if (n_ == 3) {
				const s16 k = lit_ >> 4;
				out_char(ctx_, k);
				if (k == RUN_MAX)
					n_ = 0;
				else {
					drun_ = 0;
					s = D_START;
				}
			} else
				n_++;
			break;
		default:
			return -1;
		}
		state_ = s;
	}
	return 0;
}

/* an octet out, n times */
void Mnp7::out_char(u8 ch, s16 n)
{
	while (n-- > 0 && olen_ < static_cast<s16>(sizeof(obuf_)))
		obuf_[(ohead_ + olen_++) % sizeof(obuf_)] = ch;
}

/* the output so far, up to n octets; how many */
s16 Mnp7::out(u8 *buf, s16 n)
{
	const s16 size = static_cast<s16>(sizeof(obuf_));
	s16 k = 0;
	while (k < n && olen_) {
		s16 run = olen_ < n - k ? olen_ : static_cast<s16>(n - k);
		if (run > size - ohead_)
			run = static_cast<s16>(size - ohead_);
		memcpy(buf + k, obuf_ + ohead_, static_cast<size_t>(run));
		k = static_cast<s16>(k + run);
		ohead_ = static_cast<s16>((ohead_ + run) % size);
		olen_ = static_cast<s16>(olen_ - run);
	}
	return k;
}

} // namespace dlink
