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

#include <complex>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <vector>

#include "dm_types.h"
#include "rs.h"
#include "varc_squeeze.h"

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
/* the bit of the flags of the block: the modem was set to one pair of
   wires (VARC2W, ...); the handshake does not use it */
const u8 V8_TWO_WIRE = 0x04;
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

/* The rate of a direction between an end at a samples/s and an end at
   b (4.5, rules 1 and 2): the lower in *low, and a / *low in *times;
   false if the higher is not a whole number of times the lower, or more
   than 16 times. */
bool pair_rates(u32 a, u32 b, u32 *low, u32 *times);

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

/* A code and its margin (6.9): the rate of the code (0 for the table's
   own check octets) and the margin under the Shannon bound, dB. */
struct Code {
	f64 rate;
	f64 gap_db;
};
/* The codes that a receiver of a modulated mode tries (6.9). */
extern const Code CODES[7];
/* The check octets of a codeword for a code of rate on a block of
   capacity octets (6.9). */
u8 checks_for(f64 rate, s32 capacity);

/* Selective repeat of the stream (6.5): DATA and ACK frames. */
class Arq {
public:
	/* n octets of the stream to send. */
	void write(const u8 *p, size_t n);
	/* The octets that arrived in order, moved to *out. */
	void read(std::vector<u8> *out);
	/* The octets that wait to be sent the first time, or for the
	   far end to agree on compression. */
	size_t pending() const { return outbox_.size() + squeeze.held(); }
	/* The DATA frames sent and not acknowledged. */
	size_t unacked() const { return unacked_.size(); }
	/* The next frame to send at now (samples), DATA frames of chunk
	   octets at most: true, and its kind and body. */
	bool next_frame(u64 now, size_t chunk, u8 *kind,
			std::vector<u8> *body);
	/* A SQUEEZE frame's body arrived. */
	void on_squeeze(const std::vector<u8> &body);
	/* A DATA frame's body arrived. */
	void on_data(const std::vector<u8> &body);
	/* An ACK frame's body arrived at now (samples). */
	void on_ack(u64 now, const std::vector<u8> &body);
	/* The smoothed round trip, in samples. */
	f64 srtt() const { return srtt_; }
	/* The samples a second (for the timers). */
	void set_rate(f64 fs) { fs_ = fs; srtt_ = fs; }

	u64 resent = 0;         /* DATA frames sent again */
	/* the compression of the stream (none until offered) */
	Squeeze squeeze;

private:
	struct Sent {
		u32 seq;
		std::vector<u8> body;
		u64 first, last;
		u32 sends;
		bool acked, overtaken;
	};
	f64 fs_ = 8000, srtt_ = 8000;
	std::deque<u8> outbox_;
	std::deque<Sent> unacked_;
	u32 next_seq_ = 0;
	u32 expected_ = 0;
	std::map<u32, std::vector<u8>> held_;
	std::vector<u8> inbox_;
	bool ack_due_ = false;
};

/* What a receiver found: a block, or a lost one. */
/* The last n values, the newest first, in one run of memory: a filter
   reads them with no wrap. */
template <class T>
class Recent {
public:
	/* n values of T(), the newest first. */
	explicit Recent(size_t n = 0) : n_(n), buf_(2 * n) {}
	/* v is the newest; the oldest goes. */
	void push(const T &v)
	{
		head_ = head_ ? head_ - 1 : n_ - 1;
		buf_[head_] = v;
		buf_[head_ + n_] = v;
	}
	/* The values, the newest first. */
	const T *newest() const { return &buf_[head_]; }
	/* The number of values. */
	size_t size() const { return n_; }

private:
	size_t n_, head_ = 0;
	std::vector<T> buf_;
};

/* A carrier: e^(i step n) for n = 0, 1, ..., made by turns (a sine and
   a cosine for each sample cost more). */
class Turning {
public:
	/* From e^0, step radians a sample. */
	void init(f64 step)
	{
		by_ = std::polar(1.0, step);
		at_ = 1;
		n_ = 0;
	}
	/* The value now, then one step on. */
	std::complex<f64> next()
	{
		std::complex<f64> c = at_;
		at_ *= by_;
		/* the turns keep the length 1 */
		if ((++n_ & 1023) == 0)
			at_ /= std::abs(at_);
		return c;
	}

private:
	std::complex<f64> at_ = 1, by_ = 1;
	u32 n_ = 0;
};

struct Arrived {
	bool lost = false;
	/* its decode is not over yet: a receiver's take() gives nothing
	   before it (see ScRx) */
	bool waiting = false;
	std::vector<u8> line, erased;   /* erased: empty if none known */
	Layout layout;
};

/* What a receiver tells of its line. */
struct Health {
	bool locked = false;    /* in step with the far transmitter */
	bool steady = false;    /* the line is measured */
	f64 snr_db = 0;      /* the SNR in the band in use, when steady */
};

/* The transmitter of a mode: it gives the line its samples, and takes
   its blocks from the link layer. */
class Sender {
public:
	/* (an interface) */
	virtual ~Sender() = default;
	/* The layout of the block that the transmitter needs now: true if
	   it needs one. */
	virtual bool wants(Layout *l) const = 0;
	/* The block (l.room octets) for the layout of wants(). */
	virtual void give(const u8 *line) = 0;
	/* The next sample: a level (-1 to 1), or in a direct mode the
	   number that the line carries. */
	virtual f64 next() = 0;
	/* Use table t under mark from the next sync. */
	virtual void adopt(u8 mark, const Table &t) = 0;
	/* Go back to mark 0 from the next sync. */
	virtual void reset() = 0;
	/* The mark in use, or that will be in use from the next sync. */
	virtual u8 id() const = 0;
	/* The payload bit/s of the table in use. */
	virtual s32 bps() const = 0;
	/* Send db below the level of the mode (0 or more). */
	virtual void trim(f64 db) { (void)db; }
	/* Samples that were at full scale. */
	virtual u64 clipped() const { return 0; }
};

/* The receiver of a mode: it takes the line's samples, and gives the
   link layer its blocks. */
class Receiver {
public:
	/* (an interface) */
	virtual ~Receiver() = default;
	/* One sample off the line (see Sender::next()). */
	virtual void feed(f64 x) = 0;
	/* The next block found (or lost): true and *a. */
	virtual bool take(Arrived *a) = 0;
	/* The table that the receiver asks for: true, once, and *t. */
	virtual bool proposal(Table *t) = 0;
	/* The table t is what the far end will send under mark. */
	virtual void expect(u8 mark, const Table &t) = 0;
	/* The mark of the last sync, -1 when hunting. */
	virtual s16 id() const = 0;
	/* Codewords failed: ask for a table with db more margin. */
	virtual void back_off(f64 db) = 0;
	/* Measure the line again, then ask for a table with db more
	   margin. */
	virtual void remeasure(f64 db) = 0;
	/* What it knows of the line. */
	virtual Health health() const = 0;
	/* The payload bit/s of the table that the far end uses, 0 when
	   hunting. */
	virtual s32 bps() const = 0;
	/* True for a direct mode (7): the line's numbers are the data, and
	   the level does not change. */
	virtual bool direct() const { return false; }
	/* A new measure of how late the far signal arrives against where
	   the receiver looks for it, in the receiver's samples (a part of
	   a sample, or more): true, once for each measure (at each sync).
	   A loop on the far clock uses it (Clocked). */
	virtual bool late(f64 *samples)
	{
		(void)samples;
		return false;
	}
	/* From now, a loop outside (Clocked) moves the line by each measure
	   of late(): the receiver does not move where it looks for small
	   errors.  found false: the loop looks for the far clock, and the
	   receiver does not measure the line yet; true: found. */
	virtual void steer(bool found) { (void)found; }
	/* True if each measure of late() is smooth (it does not jump with
	   the noise of one sync): the loop can then be narrow from the
	   time that it finds the far clock. */
	virtual bool smooth_late() const { return false; }
};

/* What a REPORT says (6.6). */
struct Report {
	u8 level = 255, peak = 255;     /* -2 times dBFS */
	u16 clipped = 0;
	u16 snr = 0;                    /* 0.1 dB */
	u8 trim = 0;                    /* 0.5 dB */

	/* The REPORT's 8 octets. */
	std::vector<u8> encode() const;
	/* The REPORT of the n octets at p into *r: false if it is not
	   one. */
	static bool decode(const u8 *p, size_t n, Report *r);
};

/* How the line carries the samples of a Station. */
enum class LineKind { WAVE, MU, ALAW };

/* One V.ARC end on one channel: a transmitter and a receiver of a mode,
   the line one sample at a time both ways, and the stream through the
   link layer (6). */
class Station {
public:
	/* (holds its transmitter and receiver) */
	virtual ~Station() = default;
	/* An end of transmitter tx and receiver rx, at fs samples a second
	   on a line of kind line. */
	void init(std::unique_ptr<Sender> tx, std::unique_ptr<Receiver> rx,
		  f64 fs, LineKind line);
	/* Another mode on the same link, on a line of kind line: the stream
	   and its numbers stay. */
	void change(std::unique_ptr<Sender> tx, std::unique_ptr<Receiver> rx,
		    LineKind line);
	/* One sample in, one out (see Sender::next()). */
	f64 step(f64 in);
	/* One sample in, and none out: the transmitter waits (while the
	   handshake's carrier has the line, 4.7). */
	void listen(f64 in);
	/* Send with tx from now, at the level of the link; the frames in
	   hand go on (SLOWED, 4.7). */
	void send_with(std::unique_ptr<Sender> tx);
	/* Hear with rx from now, which measures the line from the start. */
	void listen_with(std::unique_ptr<Receiver> rx);

	/* The stream to send, and the stream that arrived. */
	Arq arq;

	/* True if the far end sends with the table that this end asked
	   for, and this end with a table that the far end asked for. */
	bool loaded() const { return hears_loaded() && sends_loaded(); }
	/* (see loaded()) */
	bool hears_loaded() const
	{
		return offered_ && rx_->id() == offered_mark_;
	}
	/* (see loaded()) */
	bool sends_loaded() const { return tx_->id() != 0; }
	/* True if the receiver is in step with the far transmitter. */
	bool locked() const { return rx_->id() >= 0; }
	/* The payload bit/s of each direction. */
	s32 tx_bps() const { return tx_->bps(); }
	/* (see tx_bps()) */
	s32 rx_bps() const { return rx_->bps(); }
	/* The samples since the start. */
	u64 now() const { return now_; }
	/* The samples since the start of the mode when the first sync was
	   found, 0 for none. */
	u64 first_sync() const { return first_sync_; }
	/* The samples since the start of the mode. */
	u64 in_mode() const { return now_ - mode_at_; }
	/* What the receiver knows of the line. */
	Health health() const { return rx_->health(); }
	/* The mark of the last sync, -1 when hunting. */
	s16 rx_mark() const { return rx_->id(); }
	/* The mark that the transmitter uses. */
	u8 tx_mark() const { return tx_->id(); }
	/* The reduction of the level, dB. */
	f64 trim_db() const { return trim_db_; }
	/* The level stays db or more down from now (6 dB on one pair of
	   wires, 4.8); a lower floor gives back the level held by the floor
	   before. */
	void trim_at_least(f64 db);
	/* The receiver of the mode. */
	const Receiver &receiver() const { return *rx_; }

	/* What went by. */
	u64 blocks = 0, lost = 0, words = 0, failed = 0, corrected = 0,
	    resets = 0, proposals = 0, levels = 0;

protected:
	/* (see init()) */
	Sender &tx() { return *tx_; }
	/* (see init()) */
	Receiver &rx() { return *rx_; }

private:
	void measure(f64 in);
	void hear(f64 in);
	f64 speak();
	void mind_level(const Report &r);

	std::unique_ptr<Sender> tx_;
	std::unique_ptr<Receiver> rx_;
	f64 fs_ = 8000;
	LineKind line_ = LineKind::WAVE;
	Packer packer_;
	Unpacker unpacker_;
	u64 now_ = 0, first_sync_ = 0, mode_at_ = 0;
	u8 next_mark_ = 1;
	bool offered_ = false;
	u8 offered_mark_ = 0;
	Table offered_table_;
	u32 lost_run_ = 0;
	bool wants_reset_ = false;
	u64 silent_for_ = 0;
	s64 starved_since_ = -1;
	s32 trouble_ = 0;
	u64 words_lately_ = 0, failed_lately_ = 0;
	u64 proposed_at_ = 0, weighed_at_ = 0;
	/* the level: the reduction, when it last changed, LEVEL to send */
	f64 trim_db_ = 0, floor_db_ = 0;
	u64 trimmed_at_ = 0;
	bool level_owed_ = false;
	/* the second being measured: sum of squares, peak, at full scale,
	   samples */
	f64 sq_ = 0, peak_ = 0;
	u32 clip_ = 0, heard_ = 0;
	bool report_owed_ = false;
	Report here_;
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
class G711Tx final : public Sender {
public:
	/* See Sender. */
	bool wants(Layout *l) const override;
	/* See Sender: G711_BLOCK octets. */
	void give(const u8 *line) override;
	/* See Sender: the next codeword. */
	f64 next() override { return next_octet(); }
	/* The next codeword. */
	u8 next_octet();
	/* See Sender. */
	void adopt(u8 mark, const Table &t) override;
	/* See Sender. */
	void reset() override { next_ = 0; }
	/* See Sender. */
	u8 id() const override
	{
		return next_ >= 0 ? static_cast<u8>(next_) : id_;
	}
	/* See Sender. */
	s32 bps() const override;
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

/* The receiver: sync words, blocks, erasures and its table. */
class G711Rx final : public Receiver {
public:
	/* The receiver of a line in A-law (alaw) or mu-law. */
	void init(bool alaw);
	/* See Receiver: the codeword. */
	void feed(f64 x) override { feed_octet(static_cast<u8>(x)); }
	/* One codeword off the line. */
	void feed_octet(u8 octet);
	/* See Receiver. */
	bool take(Arrived *a) override;
	/* See Receiver. */
	bool proposal(Table *t) override;
	/* See Receiver. */
	void expect(u8 mark, const Table &t) override;
	/* See Receiver. */
	s16 id() const override { return id_; }
	/* See Receiver: ask for the full code again. */
	void back_off(f64) override { strong(); }
	/* See Receiver: the light code is not asked for until the blocks
	   are clean again. */
	void remeasure(f64) override
	{
		asked_ = light_;
		strong();
	}
	/* See Receiver. */
	Health health() const override;
	/* See Receiver. */
	s32 bps() const override;
	/* See Receiver. */
	bool direct() const override { return true; }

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

/* One V.ARC/G.711 end: the line one codeword at a time both ways. */
class G711Station : public Station {
public:
	/* An end on a line in A-law (alaw) or mu-law, at fs samples a
	   second (8000 on a G.711 line; the link's timers follow it when
	   the end changes to a waveform mode on a wider line). */
	void init(bool alaw, f64 fs = 8000);
	/* One codeword in, one out. */
	u8 step(u8 in) { return static_cast<u8>(Station::step(in)); }
	/* The receiver, for its counts. */
	const G711Rx &g711_rx() { return static_cast<G711Rx &>(rx()); }
};

/*
 *    V.ARC/L16 (7.6)
 */

const s32 L16_SYNC = 64;
const s32 L16_BLOCK = 2000;
const s32 L16_OCTETS = 2 * L16_BLOCK;
const u8 L16_FULL = 48;
const u8 L16_LIGHT = 0;
/* the sample that the transmitter sends when it has no block: not 0,
   which is a hole */
const s16 L16_FILL = 0x0101;

/* The sync word of mark m (0 to 3): L16_SYNC samples at out. */
void l16_sync(u8 mark, s16 *out);

/* The transmitter: sync words and blocks of samples, each sample two
   octets of the block, the most significant first. */
class L16Tx final : public Sender {
public:
	/* See Sender. */
	bool wants(Layout *l) const override;
	/* See Sender: L16_OCTETS octets. */
	void give(const u8 *line) override;
	/* See Sender: the next sample (full scale 1.0). */
	f64 next() override { return next_sample() / 32768.0; }
	/* The next sample. */
	s16 next_sample();
	/* See Sender. */
	void adopt(u8 mark, const Table &t) override;
	/* See Sender. */
	void reset() override { next_ = 0; }
	/* See Sender. */
	u8 id() const override
	{
		return next_ >= 0 ? static_cast<u8>(next_) : id_;
	}
	/* See Sender. */
	s32 bps() const override;

private:
	u8 id_ = 0;
	s16 next_ = -1;
	s32 at_ = 0;
	bool wanting_ = true;
	u8 block_[L16_OCTETS] = {};
	u8 check_[4] = { L16_FULL, L16_FULL, L16_FULL, L16_FULL };
};

/* The receiver: sync words, blocks, holes (8 samples of 0 in a row) and
   its table. */
class L16Rx final : public Receiver {
public:
	/* A receiver at the start. */
	L16Rx();
	/* See Receiver: the sample (full scale 1.0). */
	void feed(f64 x) override;
	/* One sample off the line. */
	void feed_sample(s16 v);
	/* See Receiver. */
	bool take(Arrived *a) override;
	/* See Receiver. */
	bool proposal(Table *t) override;
	/* See Receiver. */
	void expect(u8 mark, const Table &t) override;
	/* See Receiver. */
	s16 id() const override { return id_; }
	/* See Receiver: ask for the full code again. */
	void back_off(f64) override { strong(); }
	/* See Receiver: the light code is not asked for until the blocks
	   are clean again. */
	void remeasure(f64) override
	{
		asked_ = L16_LIGHT;
		strong();
	}
	/* See Receiver. */
	Health health() const override;
	/* See Receiver. */
	s32 bps() const override;
	/* See Receiver. */
	bool direct() const override { return true; }

	u64 blocks = 0, erased = 0, losses = 0, syncs = 0;

private:
	s16 word() const;
	void strong();
	void found(u8 mark);
	void finish();

	s16 sync_[4][L16_SYNC] = {};
	s16 recent_[L16_SYNC] = {};
	s32 recent_at_ = 0;             /* the oldest in recent_ */
	bool in_block_ = false;
	std::vector<s16> block_;
	s32 between_ = 0;
	s16 id_ = -1;
	s32 missed_ = 0;
	std::deque<Arrived> arrived_;
	bool proposed_ = false;
	bool have_proposal_ = false;
	Table proposal_;
	u8 check_[4] = { L16_FULL, L16_FULL, L16_FULL, L16_FULL };
	u8 asked_ = L16_FULL;
	s32 clean_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_H */
