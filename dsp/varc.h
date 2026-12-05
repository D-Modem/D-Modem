/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc.h - V.ARC, the wideband mode of BinModem (docs/varc-spec.md,
 *             docs/varc-spec-details.md): its block in V.8, the
 *             handshake's capabilities and agreement, the framing layer,
 *             the link layer and V.ARC/G.711, the direct mode in which
 *             the codewords of a G.711 call are the data
 *
 *    D-Modem's own code, written from the specification.  It has no
 *    BinModem code.  The handshake's signal is in varc_hello.h, the pump
 *    in dp_varc.cpp.
 *
 */

#ifndef DSP_VARC_H
#define DSP_VARC_H

#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <vector>

#include "dm_types.h"
#include "rs.h"

namespace dsp {
namespace varc {

/* the kinds of the link layer's frames (6.1) */
enum Kind : u8 {
	K_TABLE = 2, K_DATA = 3, K_ACK = 4, K_RESET = 5, K_REPORT = 6,
	K_LEVEL = 7, K_TABLE_FOR = 8, K_SQUEEZE = 9,
};

/* the largest body of a frame (5.5) and of a DATA frame's stream (6.5) */
const s32 MAX_BODY = 8192;
const s32 CHUNK = 1024;
/* DATA frames that can be unacknowledged (6.5) */
const u32 WINDOW = 512;

/* The 16-bit FCS of V.42 and X.25 (CRC-16/CCITT, reflected 0x8408,
   start 0xFFFF, the ones complement): the FCS of n octets of p, to send
   low octet first. */
u16 crc16(const u8 *p, size_t n);
/* The 32-bit FCS of V.42 (reflected 0xEDB88320, start 0xFFFFFFFF, the
   ones complement): the FCS of n octets of p, to send low octet first. */
u32 crc32(const u8 *p, size_t n);

/*
 *    The V.ARC block in V.8 (3)
 */

/* the category octet and the extension octets of the block (3.2) */
const s16 V8_OCTETS = 17;
/* The block with flags in the category octet 0x0F and 16 extension
   octets of V.8: writes V8_OCTETS octets to out and returns V8_OCTETS. */
s16 v8_block(u8 flags, u8 *out);
/* Finds a V.ARC block in the n octets of a CM or JM (the category octets
   and their extension octets): true if there is one of edition 1, and
   then its flags in *flags (if flags is not null). */
bool v8_find(const u8 *msg, s16 n, u8 *flags);

/*
 *    The handshake's messages and the agreement (4.3 to 4.5)
 */

/* the message types in bits 0 to 3 of a message's first octet */
enum Msg : u8 {
	M_MS = 0x1, M_CL = 0x2, M_ACK = 0x4, M_NAK = 0x8, M_AGAIN = 0xD,
	M_SLOWED = 0xE,
};
/* the line in bits 2 and 3 of the capabilities' octet 0 */
enum Line : u8 { L_WAVE = 0, L_L16 = 1, L_ALAW = 2, L_ULAW = 3 };
/* the modulation in octet 1 and in the selected mode */
enum Mod : u8 { MOD_DMT = 0, MOD_QAM = 1, MOD_PCM = 2 };
/* the selected mode's bits; NO_MODE: no agreement */
const u8 SEL_TWO_WIRE = 0x04, SEL_DIRECT = 0x08, SEL_LOCKED = 0x10;
const u8 NO_MODE = 0xFF;
/* the octets of the capabilities */
const s16 CAPS_OCTETS = 12;

/* One modem's capabilities (4.4). */
struct Caps {
	bool two_wire = false;
	u8 line = L_WAVE;
	u8 fit = 0;
	u8 mod = MOD_DMT;
	u8 channels = 1;
	u32 rx_rate = 8000;     /* the rate at which it hears, Hz */
	u32 tx_rate = 8000;     /* the rate at which it sends, Hz */
	u32 baud = 0;           /* the baud it asks for, 0 for any */

	/* The capabilities in CAPS_OCTETS octets at out. */
	void encode(u8 *out) const;
	/* The capabilities of CAPS_OCTETS octets at p into *c: false if a
	   receiver must reject them (bit 1 of octet 0 set, or an unknown
	   modulation). */
	static bool decode(const u8 *p, Caps *c);
};

/* The selected mode octet that the two capabilities give (4.5), the
   same at the two ends; NO_MODE when there is no agreement. */
u8 agree(const Caps &own, const Caps &far);

/* The octets of a handshake message (before its FCS): its first octet,
   then the capabilities (CL, MS), then the selected mode (MS). */
std::vector<u8> message(u8 type, const Caps *caps = nullptr, u8 sel = 0);

/*
 *    The framing layer (5)
 */

/* How the room of a block divides into codewords (5.1). */
struct Layout {
	s32 room = 0;           /* C, the octets of the block */
	s32 check = 0;          /* P, the check octets of a codeword */
	std::vector<s32> len;   /* the octets of each codeword */
	s32 payload = 0;        /* the payload octets of the block */

	/* The layout of a block of c octets with p check octets a
	   codeword: false if it is not valid. */
	bool init(s32 c, s32 p);
};

/* The scrambler's mask (5.4): n octets from the start of a block XORed
   into p. */
void scramble(u8 *p, size_t n);

/* The transmitter's side of the framing layer: frames into the payload
   of each block, then the code, the interleave and the scrambler. */
class Packer {
public:
	/* A frame of kind with n octets of body, after the others. */
	void push(u8 kind, const u8 *body, size_t n);
	/* A frame that goes ahead of the frames that wait, but not into a
	   frame that has started. */
	void push_urgent(u8 kind, const u8 *body, size_t n);
	/* The octets of frames that wait, including a frame that has
	   started. */
	size_t backlog() const;
	/* True if an urgent frame waits. */
	bool urgent_waiting() const { return !urgent_.empty(); }
	/* The next block for layout l: its l.room octets at line. */
	void fill(const Layout &l, u8 *line);

private:
	/* the octets of a frame: kind, length, body, FCS */
	static std::vector<u8> frame(u8 kind, const u8 *body, size_t n);
	/* the code for p check octets on an n-octet codeword */
	const ReedSolomon &code(s32 n, s32 p);

	u8 count_ = 0;
	u32 filler_ = 0;
	std::vector<u8> carried_;       /* the rest of a started frame */
	std::deque<std::vector<u8>> urgent_, ordinary_;
	std::map<s32, std::unique_ptr<ReedSolomon>> codes_;
};

/* What one block gave the receiver. */
struct Decoded {
	s32 words = 0;          /* codewords in the block */
	s32 failed = 0;         /* of them, the ones that did not decode */
	s32 corrected = 0;      /* octets that the code corrected */
};

/* The receiver's side of the framing layer (5.6). */
class Unpacker {
public:
	/* One block of l.room octets at line (descrambled in a copy);
	   erased (or null) marks the octets known to be missing. */
	Decoded take(const u8 *line, const Layout &l, const u8 *erased);
	/* A block that did not arrive: the partial frame is forgotten. */
	void lost();
	/* The next whole frame: true, and its kind and body. */
	bool pop(u8 *kind, std::vector<u8> *body);

private:
	/* octets into the partial frame up to its end: the octets used */
	size_t gather(const u8 *p, size_t n);
	/* the decoder for p check octets on an n-octet codeword */
	const ReedSolomon &code(s32 n, s32 p);

	std::vector<u8> partial_;
	bool have_expect_ = false;
	u8 expect_ = 0;
	u32 bad_frames_ = 0;
	std::deque<std::pair<u8, std::vector<u8>>> frames_;
	std::map<s32, std::unique_ptr<ReedSolomon>> codes_;
};

/*
 *    The link layer (6)
 */

/* A table (6.2): the check octets and the entries. */
struct Table {
	u8 check = 48;
	std::vector<u8> entries;

	/* The table's octets. */
	std::vector<u8> encode() const;
	/* The table of the n octets at p into *t: false if it is not one. */
	static bool decode(const u8 *p, size_t n, Table *t);
};

/* Selective repeat of the stream (6.5): DATA and ACK frames. */
class Arq {
public:
	/* n octets of the stream to send. */
	void write(const u8 *p, size_t n);
	/* The octets that arrived in order, moved to *out. */
	void read(std::vector<u8> *out);
	/* The octets that wait to be sent the first time. */
	size_t pending() const { return outbox_.size(); }
	/* The DATA frames sent and not acknowledged. */
	size_t unacked() const { return unacked_.size(); }
	/* The next frame to send at now (samples), DATA frames of chunk
	   octets at most: true, and its kind and body. */
	bool next_frame(u64 now, size_t chunk, u8 *kind,
			std::vector<u8> *body);
	/* A DATA frame's body arrived. */
	void on_data(const std::vector<u8> &body);
	/* An ACK frame's body arrived at now (samples). */
	void on_ack(u64 now, const std::vector<u8> &body);
	/* The smoothed round trip, in samples. */
	double srtt() const { return srtt_; }
	/* The samples a second (for the timers). */
	void set_rate(double fs) { fs_ = fs; srtt_ = fs; }

	u64 resent = 0;         /* DATA frames sent again */

private:
	struct Sent {
		u32 seq;
		std::vector<u8> body;
		u64 first, last;
		u32 sends;
		bool acked, overtaken;
	};
	double fs_ = 8000, srtt_ = 8000;
	std::deque<u8> outbox_;
	std::deque<Sent> unacked_;
	u32 next_seq_ = 0;
	u32 expected_ = 0;
	std::map<u32, std::vector<u8>> held_;
	std::vector<u8> inbox_;
	bool ack_due_ = false;
};

/*
 *    V.ARC/G.711 (7.1 to 7.4)
 */

const s32 G711_SYNC = 48;
const s32 G711_BLOCK = 952;
const u8 G711_FILL = 0x55;
const s32 G711_HOLE = 8;
const s32 G711_MISSED = 4;
const s32 G711_CLEAN = 40;
const u8 G711_FULL = 48;

/* The sync word of mark m (0 to 3): G711_SYNC octets at out. */
void g711_sync(u8 mark, u8 *out);

/* The transmitter: sync words and blocks of codewords. */
class G711Tx {
public:
	/* The layout of the block that the transmitter needs now: true if
	   it needs one. */
	bool wants(Layout *l) const;
	/* The block (G711_BLOCK octets) for the layout of wants(). */
	void give(const u8 *line);
	/* The next codeword. */
	u8 next();
	/* Use table t under mark at the start of the next block. */
	void adopt(u8 mark, const Table &t);
	/* Go back to mark 0 at the start of the next block. */
	void reset() { next_ = 0; }
	/* The mark that the transmitter uses, or will use from its next
	   block. */
	u8 id() const { return next_ >= 0 ? static_cast<u8>(next_) : id_; }
	/* The check octets of the mark in use now. */
	u8 check() const { return check_[id_ & 3]; }

private:
	u8 id_ = 0;
	s16 next_ = -1;
	s32 at_ = 0;
	bool wanting_ = true;
	u8 block_[G711_BLOCK] = {};
	u8 check_[4] = { G711_FULL, G711_FULL, G711_FULL, G711_FULL };
};

/* What the receiver found: a block, or a lost one. */
struct Arrived {
	bool lost = false;
	std::vector<u8> line, erased;
	Layout layout;
};

/* The receiver: sync words, blocks, erasures and its table. */
class G711Rx {
public:
	/* The receiver of a line in A-law (alaw) or mu-law. */
	void init(bool alaw);
	/* One codeword off the line. */
	void feed(u8 octet);
	/* The next block found (or lost): true and *a. */
	bool take(Arrived *a);
	/* The table that the receiver asks for: true, once, and *t. */
	bool proposal(Table *t);
	/* The table t is what the far end will send under mark. */
	void expect(u8 mark, const Table &t);
	/* The mark of the last sync word, -1 when hunting. */
	s16 id() const { return id_; }
	/* Ask for the full code again. */
	void back_off() { strong(); }
	/* Measure again: the light code is not asked for until the blocks
	   are clean again. */
	void remeasure()
	{
		asked_ = light_;
		strong();
	}

	u64 blocks = 0, erased = 0, losses = 0, syncs = 0;

private:
	s16 word() const;
	void strong();
	void found(u8 mark);
	void finish();

	u8 quiet_ = 0xFF;
	bool blind_ = true;             /* mu-law: each 0xFF an erasure */
	u8 light_ = 16;
	u8 sync_[4][G711_SYNC] = {};
	u8 recent_[G711_SYNC] = {};
	s32 recent_at_ = 0;             /* the oldest in recent_ */
	bool in_block_ = false;
	std::vector<u8> block_;
	s32 between_ = 0;
	s16 id_ = -1;
	s32 missed_ = 0;
	std::deque<Arrived> arrived_;
	bool proposed_ = false;
	bool have_proposal_ = false;
	Table proposal_;
	u8 check_[4] = { G711_FULL, G711_FULL, G711_FULL, G711_FULL };
	u8 asked_ = G711_FULL;
	s32 clean_ = 0;
};

/* What a REPORT says (6.6). */
struct Report {
	u8 level = 255, peak = 255;     /* -2 times dBFS */
	u16 clipped = 0;
	u16 snr = 0;                    /* 0.1 dB */
	u8 trim = 0;

	/* The REPORT's 8 octets. */
	std::vector<u8> encode() const;
};

/* One V.ARC/G.711 end: the line one codeword at a time both ways, and
   the stream through the link layer. */
class G711Station {
public:
	/* An end on a line in A-law (alaw) or mu-law. */
	void init(bool alaw);
	/* One codeword in, one out. */
	u8 step(u8 in);

	/* The stream to send, and the stream that arrived. */
	Arq arq;

	/* True if the far end sends with the table that this end asked
	   for, and this end with a table that the far end asked for. */
	bool loaded() const { return hears_loaded() && sends_loaded(); }
	/* (see loaded()) */
	bool hears_loaded() const
	{
		return offered_ && rx_.id() == offered_mark_;
	}
	/* (see loaded()) */
	bool sends_loaded() const { return tx_.id() != 0; }
	/* True if a sync word was found in the last G711_SYNC codewords
	   after a block, or a block is under way. */
	bool locked() const { return rx_.id() >= 0; }
	/* The payload bit/s of each direction. */
	s32 tx_bps() const;
	/* (see tx_bps()) */
	s32 rx_bps() const;
	/* The codewords since the start. */
	u64 now() const { return now_; }
	/* The codewords since the start when the first sync word was
	   found, 0 for none. */
	u64 first_sync() const { return first_sync_; }

	/* What went by. */
	u64 blocks = 0, lost = 0, words = 0, failed = 0, corrected = 0,
	    resets = 0, proposals = 0;
	/* The receiver, for its counts. */
	const G711Rx &rx() const { return rx_; }

private:
	void hear(u8 in);
	u8 speak();

	bool alaw_ = false;
	G711Tx tx_;
	G711Rx rx_;
	Packer packer_;
	Unpacker unpacker_;
	u64 now_ = 0, first_sync_ = 0;
	u8 next_mark_ = 1;
	bool offered_ = false;
	u8 offered_mark_ = 0;
	Table offered_table_;
	u32 lost_run_ = 0;
	bool wants_reset_ = false;
	u64 silent_for_ = 0;
	s64 starved_since_ = -1;
	/* the second being measured: sum of squares, peak, at full scale,
	   codewords */
	double sq_ = 0;
	s32 peak_ = 0;
	u32 clip_ = 0, heard_ = 0;
	bool report_owed_ = false;
	Report here_;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_H */
