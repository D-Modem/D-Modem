/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t38_gateway.cpp - a T.38 gateway between a fax machine on audio and
 *                      a T.38 end (t38_gateway.h)
 *
 *    From the audio to T.38: the V.21 receiver is always on.  Its flags
 *    give the V.21 preamble indicator, each good frame goes as HDLC data
 *    with FCS-OK, and the end of its carrier gives a sig-end and
 *    no-signal.  After a DCS from the audio, a fast receiver is on too
 *    (the DCS's rate: the TCF with the long training, then V.17 with the
 *    short one, but after a CTC).  Its data goes as T.4 data, or (ECM)
 *    as HDLC frames.  CNG and CED give their indicators.
 *
 *    From T.38 to the audio: an indicator starts the transmitter of its
 *    modulation, or a tone.  V.21 and ECM frames wait in a queue until
 *    they are whole (flags go out meanwhile).  T.4 data waits in a bit
 *    queue: the first bits go out when 100 ms of them are there (zeros
 *    before them are fill bits).  A signal that comes while one goes out
 *    waits for it to end.
 *
 *    The receivers are off while the transmitter is on (T.30 is half
 *    duplex).
 *
 */

#include <cmath>
#include <cstring>
#include <deque>
#include <new>
#include <vector>

#include "dm_types.h"
#include "dsp.h"
#include "bits.h"
#include "fax.h"
#include "fax_hdlc.h"
#include "t38.h"
#include "t38_gateway.h"

namespace dsp {

/* frame control fields as they come off the line (T.30 5.3.6), without
   the lowest bit (who sent it) */
enum {
	GW_DIS = 0x80, GW_CSI = 0x40, GW_DCS = 0x82, GW_TSI = 0x42,
	GW_MCF = 0x8c, GW_DCN = 0xfa, GW_CTC = 0x12, GW_PPS = 0xbe,
	GW_EOM = 0x8e, GW_MPS = 0x4e, GW_EOP = 0x2e,
	GW_PRI_EOM = 0x9e, GW_PRI_MPS = 0x5e, GW_PRI_EOP = 0x3e,
};

#define GW_ADDR         0xff
#define GW_FRAME_MAX    270     /* a frame and its FCS (ECM: 256 + 4) */
#define GW_CHUNK_MAX    300     /* data octets in a packet */
#define GW_PREBUF_MS    100     /* T.4 bits before the first goes out */
#define GW_END_MS       100     /* no fast carrier: the signal ended */
#define GW_CED_MAX_MS   4000    /* the longest CED we play */
#define GW_TONE_MS      200     /* a tone this long is CNG or CED */
#define GW_GAP_MS       75      /* between two signals (T.30 5.3.2.4) */

/* the fast modulations: the DCS's rate bits (11 to 14 as bit 0 to 3),
   T.38's data type and its training indicator (V.17: the short one,
   the long one is the next) */
static const struct gw_rate {
	enum fax_mod mod;
	s32 bps;
	u16 bits;
	s16 v17;
	s16 data, ind;
} gw_rates[] = {
	{ FM_V17_14400, 14400, 0x8, 1, T38_DATA_V17_14400, T38_IND_V17_14400_SHORT },
	{ FM_V17_12000, 12000, 0xa, 1, T38_DATA_V17_12000, T38_IND_V17_12000_SHORT },
	{ FM_V17_9600,  9600,  0x9, 1, T38_DATA_V17_9600,  T38_IND_V17_9600_SHORT },
	{ FM_V17_7200,  7200,  0xb, 1, T38_DATA_V17_7200,  T38_IND_V17_7200_SHORT },
	{ FM_V29_9600,  9600,  0x1, 0, T38_DATA_V29_9600,  T38_IND_V29_9600 },
	{ FM_V29_7200,  7200,  0x3, 0, T38_DATA_V29_7200,  T38_IND_V29_7200 },
	{ FM_V27_4800,  4800,  0x2, 0, T38_DATA_V27_4800,  T38_IND_V27_4800 },
	{ FM_V27_2400,  2400,  0x0, 0, T38_DATA_V27_2400,  T38_IND_V27_2400 },
};
#define GW_NRATES ((s16)(sizeof(gw_rates) / sizeof(gw_rates[0])))

/* the row of rate bits v of a DCS or a CTC, -1 if there is none */
static s16 rate_of_bits(u16 v)
{
	for (s16 k = 0; k < GW_NRATES; k++)
		if (gw_rates[k].bits == v)
			return k;
	return -1;
}

/* the row of indicator ind (*long_train: V.17's long training), -1 if
   it is not a fast modulation's */
static s16 rate_of_ind(s16 ind, s16 *long_train)
{
	for (s16 k = 0; k < GW_NRATES; k++) {
		if (gw_rates[k].ind == ind ||
		    (gw_rates[k].v17 && gw_rates[k].ind + 1 == ind)) {
			*long_train = gw_rates[k].ind != ind;
			return k;
		}
	}
	return -1;
}

/* the row of data type t, -1 if it is not a fast modulation's */
static s16 rate_of_data(s16 t)
{
	for (s16 k = 0; k < GW_NRATES; k++)
		if (gw_rates[k].data == t)
			return k;
	return -1;
}

/* bit b (from 1) of a FIF of len octets; 0 past its end */
static s16 fif_bit(const unsigned char *fif, s16 len, s16 b)
{
	if ((b - 1) / 8 >= len)
		return 0;
	return (fif[(b - 1) / 8] >> ((b - 1) % 8)) & 1;
}

/* bit b (from 1) of a FIF of len octets set to v (no change past its
   end) */
static void fif_set(unsigned char *fif, s16 len, s16 b, s16 v)
{
	if ((b - 1) / 8 >= len)
		return;
	if (v)
		fif[(b - 1) / 8] |= 1 << ((b - 1) % 8);
	else
		fif[(b - 1) / 8] &= ~(1 << ((b - 1) % 8));
}

/* the rate bits (11 to 14 as bit 0 to 3) of a FIF of len octets */
static u16 fif_rate(const unsigned char *fif, s16 len)
{
	return fif_bit(fif, len, 11) | fif_bit(fif, len, 12) << 1 |
		fif_bit(fif, len, 13) << 2 | fif_bit(fif, len, 14) << 3;
}

/* the TSI or CSI in len octets d (the last character first) into id */
static void ident_of(char *id, const unsigned char *d, s16 len)
{
	s16 k, n = 0, s;
	if (len > 20)
		len = 20;
	for (k = len - 1; k >= 0; k--)
		id[n++] = d[k] >= 32 && d[k] < 127 ? d[k] : ' ';
	while (n && id[n - 1] == ' ')
		n--;
	id[n] = 0;
	for (s = 0; id[s] == ' '; s++)
		;
	memmove(id, id + s, n - s + 1);
}

typedef std::vector<unsigned char> GwFrame;

/* what goes out on the audio */
enum gw_tx { GTX_NONE, GTX_CNG, GTX_CED, GTX_V21, GTX_FAST,
	     GTX_GAP };         /* silence between two signals */

/* the V.21 stream to the audio: octets of the frames, and their ends */
enum { V21S_FCS_OK = -1, V21S_ABORT = -2 };

/* the FCS (bits.h's hdlc_fcs()) crc after one more octet c */
static u32 fcs_step(u32 crc, unsigned char c)
{
	crc ^= c;
	for (s16 k = 0; k < 8; k++)
		crc = crc & 1 ? (crc >> 1) ^ 0x8408 : crc >> 1;
	return crc;
}

/* the gateway: HDLC on V.21 and on the fast modulation (ECM), both
   ways; V.21 to the audio streams its frames (see v21_tx_bit()) */
struct T38Gw : HdlcTx<T38Gw, GW_FRAME_MAX, HdlcEcm>,
	       HdlcRx<T38Gw, GW_FRAME_MAX, HdlcV21>,
	       HdlcRx<T38Gw, GW_FRAME_MAX, HdlcEcm> {
	typedef HdlcTx<T38Gw, GW_FRAME_MAX, HdlcEcm> EcmTx;
	typedef HdlcRx<T38Gw, GW_FRAME_MAX, HdlcV21> V21Rx;
	typedef HdlcRx<T38Gw, GW_FRAME_MAX, HdlcEcm> EcmRx;

	struct t38gw_config cfg;
	struct t38gw_status st;
	s32 srate;
	s64 now;                        /* samples since the start */

	/* the call, from the frames: the DCS's rate and ECM, who sends */
	s16 rate;                       /* row of gw_rates, -1: no DCS */
	s16 ecm;
	s16 audio_sends;                /* the last DCS came from the audio */
	s16 audio_long;                 /* the audio's next fast signal has
					   the long training */
	s16 t38_long;                   /* and the T.38 end's */
	s16 post_cmd;                   /* a page's command went: its MCF
					   counts the page */

	/* to the audio */
	FaxTx tx;
	enum gw_tx tx_kind;
	s32 tx_count;                   /* samples of a tone */
	enum gw_tx next_kind;           /* waits for tx to end */
	s16 next_rate, next_long;
	s16 tx_rate;                    /* the fast signal's row */
	s64 v21_ind_at;                 /* when its preamble indicator came */
	std::deque<GwFrame> ecmq;       /* whole ECM frames to send */
	s16 v21_end, ecm_end;           /* no more frames of the signal */
	/* V.21 to the audio, as its octets come: the octets and the ends
	   of the frames (V21S_*), the bits going out */
	std::deque<s16> v21s;
	s16 v21_open;                   /* octets of a frame in v21s, its
					   end not yet */
	u32 vt_bits;                    /* the bits of the unit going out */
	s16 vt_n, vt_pos;               /* its bits, those out */
	s16 vt_stuff;                   /* with zeros stuffed (not a flag
					   or an abort) */
	s16 vt_ones;                    /* ones in a row in it */
	s16 vt_frame;                   /* in a frame */
	u32 vt_crc;
	s32 vt_flags;                   /* flags since the start or the
					   last frame */
	s32 vt_lead;                    /* flags before the first frame */
	std::deque<unsigned char> t4q;  /* T.4 bits, 1 an octet */
	s16 t4_end, t4_started;
	unsigned char in_frame[GW_FRAME_MAX];   /* a frame coming from T.38 */
	s16 in_len, in_lost;

	/* from the audio */
	FaxRx v21;
	FaxRx fast;
	FaxRxMemory mem;
	s16 fast_on;                    /* fast receiver inited */
	s16 fast_rate;                  /* its row of gw_rates */
	s16 fast_sig;                   /* its signal goes to T.38 */
	u16 flag_reg;                   /* V.21's last bits: flags? */
	s16 flags;                      /* flags in a row */
	s16 flag_gap;                   /* bits since the last flag */
	s16 audio_tcf, t38_tcf;         /* the side's next fast signal is
					   the TCF (T.4 zeros, also with
					   ECM) */
	s16 fast_hdlc;                  /* the fast signal from the audio
					   has ECM frames */
	s16 tx_hdlc;                    /* and the one to it */
	s16 v21_sig;                    /* its preamble went to T.38 */
	unsigned char t4buf[GW_CHUNK_MAX];
	s16 t4len;                      /* octets in t4buf */
	s16 t4bits;                     /* bits of the octet at t4len */
	CngDetect cng;
	s16 cng_sent;
	Goertzel ced_g;
	float ced_e;
	s16 ced_n, ced_blocks, ced_sent;
	s16 last_ind;                   /* the last indicator sent, -1 */

	/* the HDLC transmitter's next frame of the queue (-1: the end, 0:
	   none yet) */
	s16 next_frame(std::deque<GwFrame> &q, s16 end, unsigned char *buf,
		       s16 max)
	{
		if (q.empty())
			return end ? -1 : 0;
		GwFrame f = q.front();
		q.pop_front();
		s16 n = static_cast<s16>(f.size() < static_cast<size_t>(max) ?
					 f.size() : max);
		memcpy(buf, f.data(), n);
		return n;
	}
	/* (HdlcTx) the next ECM frame */
	s16 hdlc_tx_next(HdlcEcm, unsigned char *buf, s16 max)
	{
		return next_frame(ecmq, ecm_end, buf, max);
	}
	void hdlc_rx_frame(HdlcV21, const unsigned char *d, s16 len,
			   bool whole);
	void hdlc_rx_frame(HdlcEcm, const unsigned char *d, s16 len,
			   bool whole);

	void init(const struct t38gw_config *c);
	void frame_seen(unsigned char *d, s16 len, s16 from_audio);
	void dis_limit(unsigned char *d, s16 len);
	/* to T.38 */
	void send_ind(s16 ind);
	void send_data(s16 type, s16 ftype, const unsigned char *d, s16 n,
		       s16 end);
	s16 max_data() const;
	void send_frame(s16 type, const unsigned char *d, s16 len, s16 ok);
	void t4_flush(s16 last);
	void v21_bit(s16 bit);
	void start_v21_sig();
	void fast_bit(s16 bit);
	void start_fast_sig();
	void v21_end_sig();
	void fast_end_sig();
	void start_fast_rx();
	void restart_rx();
	void tones(float x);
	void rx_sample(float x);
	/* to the audio */
	void want_tx(enum gw_tx kind, s16 r, s16 long_train);
	void start_tx();
	void tx_ended();
	float tx_sample();
	s16 t4_bit();
	void rx_v21(const struct t38_ifp *p);
	s16 v21_tx_bit();
	bool v21_ready() const;
	void in_reset();
	void rx_fast(const struct t38_ifp *p);
	void rx(const struct t38_ifp *p);
};

/* FaxRx callback: a V.21 bit from the audio */
static void gw_v21_bit(void *ctx, s16 bit)
{
	static_cast<T38Gw *>(ctx)->v21_bit(bit);
}

/* FaxRx callback: a fast modulation's bit from the audio */
static void gw_fast_bit(void *ctx, s16 bit)
{
	static_cast<T38Gw *>(ctx)->fast_bit(bit);
}

/* FaxTx callback: the next V.21 bit to the audio */
static s16 gw_v21_tx_bit(void *ctx)
{
	return static_cast<T38Gw *>(ctx)->v21_tx_bit();
}

/* FaxTx callback: the next T.4 bit to the audio */
static s16 gw_t4_bit(void *ctx)
{
	return static_cast<T38Gw *>(ctx)->t4_bit();
}

/* a new gateway as cfg c says, nothing heard */
void T38Gw::init(const struct t38gw_config *c)
{
	cfg = *c;
	srate = cfg.srate > 0 ? cfg.srate : 8000;
	memset(&st, 0, sizeof(st));
	now = 0;
	rate = -1;
	ecm = 0;
	audio_sends = 0;
	audio_long = t38_long = 1;
	post_cmd = 0;
	tx_kind = next_kind = GTX_NONE;
	tx_count = 0;
	next_rate = -1;
	next_long = 0;
	tx_rate = -1;
	v21_ind_at = 0;
	v21_end = ecm_end = 0;
	v21_open = 0;
	vt_bits = 0;
	vt_n = vt_pos = vt_stuff = vt_ones = vt_frame = 0;
	vt_crc = 0;
	vt_flags = vt_lead = 0;
	t4_end = t4_started = 0;
	in_len = in_lost = 0;
	memset(&mem, 0, sizeof(mem));
	fast_on = 0;
	fast_rate = -1;
	fast_sig = 0;
	flag_reg = 0;
	flags = 0;
	flag_gap = 0;
	audio_tcf = t38_tcf = 0;
	fast_hdlc = tx_hdlc = 0;
	v21_sig = 0;
	t4len = t4bits = 0;
	cng.init(srate);
	cng_sent = 0;
	ced_g.init(2100, static_cast<s16>(ms2samples(20, srate)), srate);
	ced_e = 0;
	ced_n = ced_blocks = ced_sent = 0;
	last_ind = -1;
	v21.init(FM_V21, 0, srate, gw_v21_bit, this, nullptr);
	V21Rx::hdlc_rx_reset();
	EcmRx::hdlc_rx_reset();
}

/* the configuration's limits in what there is of a DIS or DTC (d, its
   first len octets, from the address on; no change to other frames):
   no V.8, no ECM, no faster modem.  The same again changes nothing */
void T38Gw::dis_limit(unsigned char *d, s16 len)
{
	if (len < 4 || d[0] != GW_ADDR || (d[2] & 0xfe) != GW_DIS)
		return;
	unsigned char *fif = d + 3;
	s16 n = len - 3;
	fif_set(fif, n, 6, 0);                  /* no V.8 */
	if (cfg.no_ecm)
		fif_set(fif, n, 27, 0);
	if (cfg.max_bps > 0 && cfg.max_bps < 12000)
		fif_set(fif, n, 14, 0);         /* no V.17 */
	if (cfg.max_bps > 0 && cfg.max_bps < 7200) {
		fif_set(fif, n, 11, 0);         /* no V.29 */
		fif_set(fif, n, 12, 1);
	}
}

/* a whole frame (d, len octets without the FCS, the bits as T.30 has
   them) on its way through, from the audio or from T.38: the DIS and
   the DTC changed as the configuration says, the call's state from
   the others */
void T38Gw::frame_seen(unsigned char *d, s16 len, s16 from_audio)
{
	if (len < 3 || d[0] != GW_ADDR)
		return;
	unsigned char *fif = d + 3;
	s16 n = len - 3;
	s16 fcf = d[2] & 0xfe, k;

	st.fax = 1;
	switch (fcf) {
	case GW_DIS:                    /* also DTC */
		dis_limit(d, len);
		break;
	case GW_DCS:
		k = rate_of_bits(fif_rate(fif, n));
		if (k >= 0)
			rate = k;
		ecm = fif_bit(fif, n, 27);
		audio_sends = from_audio;
		/* the TCF follows, then the pages (a V.17 short training
		   after the TCF of this rate) */
		if (fast_on) {
			fast.release();
			fast_on = 0;
		}
		memset(&mem, 0, sizeof(mem));
		audio_long = t38_long = 1;
		audio_tcf = from_audio;
		t38_tcf = !from_audio;
		start_fast_rx();
		st.bps = rate >= 0 ? gw_rates[rate].bps : 0;
		st.ecm = ecm;
		st.audio_sends = from_audio;
		DSP_DBG("t38gw: DCS from the %s: %d bit/s%s\n",
			from_audio ? "audio" : "T.38", (int)st.bps,
			ecm ? ", ECM" : "");
		break;
	case GW_CTC:
		k = rate_of_bits(fif_rate(fif, n));
		if (k >= 0)
			rate = k;
		if (from_audio) {
			audio_long = 1;
			start_fast_rx();
		} else {
			t38_long = 1;
		}
		break;
	case GW_TSI:
	case GW_CSI:
		ident_of(from_audio ? st.audio_ident : st.t38_ident, fif, n);
		break;
	case GW_EOM: case GW_MPS: case GW_EOP:
	case GW_PRI_EOM: case GW_PRI_MPS: case GW_PRI_EOP:
		post_cmd = 1;
		break;
	case GW_PPS:
		/* its first octet: the command after the block (NULL: the
		   page goes on) */
		post_cmd = n > 0 && fif[0] != 0;
		break;
	case GW_MCF:
		if (post_cmd)
			st.pages++;
		post_cmd = 0;
		break;
	case GW_DCN:
		st.done = 1;
		break;
	default:
		break;
	}
}


/*
 *    from the audio to T.38
 */

/* indicator ind to T.38, unless it is the last one sent */
void T38Gw::send_ind(s16 ind)
{
	struct t38_ifp p;
	if (ind == last_ind)
		return;
	last_ind = ind;
	memset(&p, 0, sizeof(p));
	p.type = ind;
	if (cfg.t38_tx)
		cfg.t38_tx(cfg.ctx, &p);
}

/* a data packet of type to T.38: n octets as field ftype (none if n is
   0), then end, a field without data (-1: none) */
void T38Gw::send_data(s16 type, s16 ftype, const unsigned char *d, s16 n,
		      s16 end)
{
	struct t38_ifp p;
	memset(&p, 0, sizeof(p));
	p.data = 1;
	p.type = type;
	if (n > 0) {
		p.field[p.nfields].type = ftype;
		p.field[p.nfields].data = d;
		p.field[p.nfields++].len = n;
	}
	if (end >= 0)
		p.field[p.nfields++].type = end;
	if (cfg.t38_tx)
		cfg.t38_tx(cfg.ctx, &p);
	last_ind = -1;
}

/* the most data octets in a packet */
s16 T38Gw::max_data() const
{
	return static_cast<s16>(cfg.t38_max_data > 0 &&
				cfg.t38_max_data < GW_CHUNK_MAX ?
				cfg.t38_max_data : GW_CHUNK_MAX);
}

/* a frame of len octets (its FCS not in them) to T.38 on data type, in
   packets of max_data() octets, the last with FCS-OK or FCS-BAD; its
   bits the T.38 way round */
void T38Gw::send_frame(s16 type, const unsigned char *d, s16 len, s16 ok)
{
	unsigned char b[GW_FRAME_MAX];
	s16 max = max_data(), pos = 0;
	if (len > GW_FRAME_MAX)
		len = GW_FRAME_MAX;
	t38_reverse(b, d, len);
	while (len - pos > max) {
		send_data(type, T38_HDLC_DATA, b + pos, max, -1);
		pos = static_cast<s16>(pos + max);
	}
	send_data(type, T38_HDLC_DATA, b + pos, static_cast<s16>(len - pos),
		  ok ? T38_HDLC_FCS_OK : T38_HDLC_FCS_BAD);
}

/* (HdlcRx) what came before a V.21 flag: a good frame to T.38 (the
   preamble first), changed by frame_seen() */
void T38Gw::hdlc_rx_frame(HdlcV21, const unsigned char *d, s16 len,
			  bool whole)
{
	unsigned char f[GW_FRAME_MAX];
	if (len < 5 || !whole)
		return;
	if (hdlc_fcs(d, len) != HDLC_FCS_GOOD) {
		if (!v21_sig)
			return;         /* (noise, not a V.21 signal) */
		DSP_DBG("t38gw: audio V.21 frame with a bad FCS\n");
		send_frame(T38_DATA_V21, d, len - 2, 0);
		return;
	}
	if (!v21_sig)
		start_v21_sig();
	memcpy(f, d, len - 2);
	frame_seen(f, len - 2, 1);
	send_frame(T38_DATA_V21, f, len - 2, 1);
}

/* (HdlcRx) what came before a flag on the fast modulation: an ECM
   frame to T.38 */
void T38Gw::hdlc_rx_frame(HdlcEcm, const unsigned char *d, s16 len,
			  bool whole)
{
	if (!fast_sig || len < 5 || !whole || fast_rate < 0)
		return;
	send_frame(gw_rates[fast_rate].data, d, len - 2,
		   hdlc_fcs(d, len) == HDLC_FCS_GOOD);
}

/* a V.21 signal from the audio: its preamble indicator to T.38 (a
   fast signal before it has ended, and a tone to the audio stops: the
   other machine is there) */
void T38Gw::start_v21_sig()
{
	fast_end_sig();
	send_ind(T38_IND_V21_PREAMBLE);
	v21_sig = 1;
	if (tx_kind == GTX_CNG || tx_kind == GTX_CED)
		tx_kind = GTX_NONE;
}

/* a V.21 bit: four flags in a row are the preamble (a fast signal
   before it has ended), then the frames */
void T38Gw::v21_bit(s16 bit)
{
	flag_reg = static_cast<u16>((flag_reg >> 1) | (bit ? 0x80 : 0));
	if (flag_gap < 100)
		flag_gap++;
	if ((flag_reg & 0xff) == 0x7e) {
		flags = flag_gap == 8 ? flags + 1 : 1;
		flag_gap = 0;
		if (flags >= 4 && !v21_sig)
			start_v21_sig();
	}
	V21Rx::hdlc_rx_bit(bit);
}

/* the T.4 octets so far to T.38 (last: with T.4 sig-end, the octet
   begun with them) */
void T38Gw::t4_flush(s16 last)
{
	if (fast_rate < 0)
		return;
	s16 n = t4len + (last && t4bits ? 1 : 0);
	if (n > 0 || last)
		send_data(gw_rates[fast_rate].data,
			  last ? T38_T4_SIG_END : T38_T4_DATA, t4buf, n,
			  last && n == 0 ? T38_T4_SIG_END : -1);
	t4len = t4bits = 0;
	t4buf[0] = 0;
}

/* the fast receiver trained: its indicator to T.38, the signal's
   data after it */
void T38Gw::start_fast_sig()
{
	const struct gw_rate *r = &gw_rates[fast_rate];
	/* (the V.21 receiver's carrier may take this one for its own) */
	v21_end_sig();
	V21Rx::hdlc_rx_reset();
	fast_hdlc = ecm && !audio_tcf;
	audio_tcf = 0;
	send_ind(static_cast<s16>(r->ind + (r->v17 && audio_long)));
	fast_sig = 1;
	t4len = t4bits = 0;
	EcmRx::hdlc_rx_reset();
	DSP_DBG("t38gw: audio %d bit/s signal\n", (int)r->bps);
}

/* a bit of the fast modulation (the first ones start its signal):
   ECM frames, or T.4 data in octets (the first bit at the top) of some
   20 ms */
void T38Gw::fast_bit(s16 bit)
{
	if (!fast_sig)
		start_fast_sig();
	if (fast_hdlc) {
		EcmRx::hdlc_rx_bit(bit);
		return;
	}
	if (t4bits == 0)
		t4buf[t4len] = 0;
	if (bit)
		t4buf[t4len] |= 0x80 >> t4bits;
	if (++t4bits == 8) {
		t4bits = 0;
		s32 max = max_data();
		s32 chunk = gw_rates[fast_rate].bps / 8 / 50;
		if (chunk > max)
			chunk = max;
		if (++t4len >= chunk)
			t4_flush(0);
	}
}

/* the V.21 signal from the audio ended: sig-end and no-signal */
void T38Gw::v21_end_sig()
{
	if (!v21_sig)
		return;
	send_data(T38_DATA_V21, 0, nullptr, 0, T38_HDLC_SIG_END);
	send_ind(T38_IND_NO_SIGNAL);
	v21_sig = 0;
	flags = 0;
}

/* the fast signal from the audio ended (or V.21 came instead): its end
   to T.38, the receiver again for the next one (V.17: the short
   training) */
void T38Gw::fast_end_sig()
{
	if (!fast_sig)
		return;
	if (fast_hdlc) {
		send_data(gw_rates[fast_rate].data, 0, nullptr, 0,
			  T38_HDLC_SIG_END);
	} else {
		t4_flush(1);
	}
	send_ind(T38_IND_NO_SIGNAL);
	fast_sig = 0;
	audio_long = 0;
	start_fast_rx();
}

/* the fast receiver on, at the DCS's rate, when the audio sends the
   pages (off else) */
void T38Gw::start_fast_rx()
{
	if (fast_on) {
		fast.save(&mem);
		fast.release();
		fast_on = 0;
	}
	if (!audio_sends || rate < 0 || st.done)
		return;
	fast_rate = rate;
	if (!fast.init(gw_rates[rate].mod, gw_rates[rate].v17 && !audio_long,
		       srate, gw_fast_bit, this, &mem))
		fast_on = 1;
	EcmRx::hdlc_rx_reset();
}

/* the receivers from the start (after a transmission) */
void T38Gw::restart_rx()
{
	v21.init(FM_V21, 0, srate, gw_v21_bit, this, nullptr);
	V21Rx::hdlc_rx_reset();
	flags = 0;
	flag_reg = 0;
	start_fast_rx();
	cng.init(srate);
	ced_blocks = 0;
}

/* CNG and CED from the audio as indicators (CED's end: no-signal) */
void T38Gw::tones(float x)
{
	if (v21_sig || fast_sig)
		return;
	if (!cng_sent) {
		cng.sample(x);
		if (cng.run_ms() >= GW_TONE_MS) {
			send_ind(T38_IND_CNG);
			cng_sent = 1;
		}
	}
	ced_e += x * x;
	if (++ced_n < ms2samples(20, srate)) {
		ced_g.run(x);
		return;
	}
	ced_g.run(x);
	/* most of the block's power at 2100 Hz, and not too quiet */
	float mean = ced_e / ced_n;
	bool on = mean > tone_power(100) && ced_g.power > 0.6f * mean;
	ced_e = 0;
	ced_n = 0;
	if (on) {
		if (++ced_blocks * 20 >= GW_TONE_MS && !ced_sent) {
			send_ind(T38_IND_CED);
			ced_sent = 1;
		}
	} else {
		if (ced_sent == 1 && ced_blocks)
			send_ind(T38_IND_NO_SIGNAL);
		if (ced_sent)
			ced_sent = 2;
		ced_blocks = 0;
	}
}

/* an audio sample to the receivers.  While a signal goes out they get
   silence (T.30 is half duplex), and keep their time: they are ready
   when it ends.  While a tone goes out, all but the tone detectors */
void T38Gw::rx_sample(float x)
{
	if (tx_kind == GTX_V21 || tx_kind == GTX_FAST || tx_kind == GTX_GAP)
		x = 0;
	else if (tx_kind == GTX_NONE)
		tones(x);
	v21.sample(x);
	if (v21_sig && v21.carrier_run < -ms2samples(20, srate)) {
		v21_end_sig();
		V21Rx::hdlc_rx_reset();
	}
	if (!fast_on)
		return;
	fast.sample(x);
	if (!fast_sig && fast.trained && fast.stage == FaxRx::RXS_DATA)
		start_fast_sig();
	else if (fast_sig && fast.carrier_run < -ms2samples(GW_END_MS, srate)) {
		fast_end_sig();
	}
}


/*
 *    from T.38 to the audio
 */

/* a signal of kind to send (row r, the long training): now, or after
   the one going out (a tone stops for it) */
void T38Gw::want_tx(enum gw_tx kind, s16 r, s16 long_train)
{
	next_kind = kind;
	next_rate = r;
	next_long = long_train;
	if (kind == GTX_V21) {
		v21_end = 0;
		v21_ind_at = now;
	} else if (kind == GTX_FAST) {
		if (ecm && !t38_tcf) {
			ecm_end = 0;
		} else {
			t4_end = 0;
			t4_started = 0;
		}
	}
	if (tx_kind == GTX_CNG || tx_kind == GTX_CED)
		tx_kind = GTX_NONE;
	if (tx_kind == GTX_NONE)
		start_tx();
}

/* the signal that waits, on the audio; the receivers' signals end */
void T38Gw::start_tx()
{
	enum gw_tx kind = next_kind;
	next_kind = GTX_NONE;
	if (kind == GTX_NONE)
		return;
	v21_end_sig();
	fast_end_sig();
	restart_rx();
	tx_kind = kind;
	tx_count = 0;
	if (kind == GTX_V21) {
		/* a second of flags from the indicator (some of it gone
		   while the signal before went out), three at the end */
		s32 gone = static_cast<s32>((now - v21_ind_at) * 300 / srate);
		s32 lead = 300 - gone;
		if (lead < 64)
			lead = 64;
		vt_lead = lead / 8;
		vt_flags = 0;
		vt_n = vt_pos = vt_ones = vt_frame = 0;
		tx.init(FM_V21, 0, srate, gw_v21_tx_bit, this);
	} else if (kind == GTX_FAST) {
		const struct gw_rate *r = &gw_rates[next_rate];
		tx_rate = next_rate;
		tx_hdlc = ecm && !t38_tcf;
		t38_tcf = 0;
		DSP_DBG("t38gw: to the audio, %d bit/s%s%s\n", (int)r->bps,
			next_long ? " (long training)" : "",
			tx_hdlc ? ", ECM" : "");
		if (tx_hdlc) {
			/* 200 ms of flags first, as a fax machine */
			EcmTx::hdlc_tx_start(r->bps / 5 / 8 * 8 + 8, 3 * 8);
			tx.init(r->mod, r->v17 && !next_long, srate,
				EcmTx::hdlc_tx_cb, this);
		} else {
			tx.init(r->mod, r->v17 && !next_long, srate,
				gw_t4_bit, this);
		}
	}
}

/* the signal to the audio is through: the next after a gap */
void T38Gw::tx_ended()
{
	if ((tx_kind == GTX_V21 || tx_kind == GTX_FAST) &&
	    next_kind != GTX_NONE) {
		tx_kind = GTX_GAP;
		tx_count = 0;
		return;
	}
	tx_kind = GTX_NONE;
	if (next_kind != GTX_NONE)
		start_tx();
}

/* the next T.4 bit to the audio: zeros (fill) until enough of them
   are there, FAX_BIT_END after the last one */
s16 T38Gw::t4_bit()
{
	if (!t4_started) {
		s32 need = ms2samples(GW_PREBUF_MS, 1000) *
			(tx_rate >= 0 ? gw_rates[tx_rate].bps : 9600) / 1000;
		if (static_cast<s32>(t4q.size()) >= need || t4_end)
			t4_started = 1;
		else
			return 0;
	}
	if (t4q.empty()) {
		if (t4_end)
			return FAX_BIT_END;
		st.underruns++;
		return 0;
	}
	s16 b = t4q.front();
	t4q.pop_front();
	return b;
}

/* the next audio sample: the transmitter, a tone, or silence */
float T38Gw::tx_sample()
{
	float y = 0;
	switch (tx_kind) {
	case GTX_V21:
	case GTX_FAST:
		y = tx.sample();
		if (tx.done)
			tx_ended();
		break;
	case GTX_CNG:
		/* 1100 Hz, 0.5 s on, 3 s off */
		if (tx_count % ms2samples(3500, srate) < ms2samples(500, srate))
			y = FAX_CED_RMS * 1.41421f * 0.5f *
				sinf(2 * static_cast<float>(M_PI) * 1100 *
				     tx_count / srate);
		tx_count++;
		break;
	case GTX_GAP:
		if (++tx_count >= ms2samples(GW_GAP_MS, srate))
			tx_ended();
		break;
	case GTX_CED:
		y = FAX_CED_RMS * 1.41421f *
			sinf(2 * static_cast<float>(M_PI) * 2100 * tx_count / srate);
		if (++tx_count >= ms2samples(GW_CED_MAX_MS, srate))
			tx_ended();
		break;
	default:
		break;
	}
	return y;
}

/* no frame coming from T.38 (one streaming to the audio is aborted) */
void T38Gw::in_reset()
{
	if (v21_open)
		v21s.push_back(V21S_ABORT);
	v21_open = 0;
	in_len = in_lost = 0;
}

/* the next frame can start: its end has come, or some of its octets
   (they come as fast as they go) */
bool T38Gw::v21_ready() const
{
	if (v21s.size() >= 4)
		return true;
	for (s16 v : v21s)
		if (v < 0)
			return true;
	return false;
}

/* the next V.21 bit to the audio: flags (vt_lead of them first, one at
   least between frames), the frames' octets as they come with the
   stuffed zeros, each frame's FCS; an abort (and flags) when a frame
   has no octet in time.  FAX_BIT_END after three flags, once the signal
   ended */
s16 T38Gw::v21_tx_bit()
{
	s16 bit;

	if (vt_stuff && vt_ones == 5) {
		vt_ones = 0;
		return 0;
	}
	if (vt_pos < vt_n) {
		bit = (vt_bits >> vt_pos++) & 1;
		vt_ones = vt_stuff && bit ? vt_ones + 1 : 0;
		return bit;
	}
	/* the next unit: an octet of the frame, its FCS, an abort, a
	   flag, or the end */
	vt_pos = 0;
	if (vt_frame) {
		s16 v = v21s.empty() ? V21S_ABORT : v21s.front();
		if (v21s.empty())
			st.underruns++;
		else
			v21s.pop_front();
		if (v >= 0) {
			vt_bits = static_cast<u32>(v);
			vt_n = 8;
			vt_stuff = 1;
			vt_crc = fcs_step(vt_crc, static_cast<unsigned char>(v));
		} else if (v == V21S_FCS_OK) {
			vt_bits = (vt_crc ^ 0xffff) & 0xffff;
			vt_n = 16;
			vt_stuff = 1;
			vt_frame = 0;
			vt_flags = 0;
		} else {
			/* an abort: seven ones and more */
			if (v21s.empty() && !v21_end)
				DSP_DBG("t38gw: a V.21 frame from T.38 was late\n");
			vt_bits = 0xff;
			vt_n = 8;
			vt_stuff = 0;
			vt_frame = 0;
			vt_flags = 0;
		}
		return v21_tx_bit();
	}
	/* between frames */
	while (!v21s.empty() && v21s.front() < 0)
		v21s.pop_front();               /* (an end without a frame) */
	if (vt_flags >= vt_lead && !v21s.empty() && v21_ready()) {
		vt_frame = 1;
		vt_crc = 0xffff;
		vt_lead = 1;

		return v21_tx_bit();
	}
	if (v21_end && v21s.empty() && vt_flags >= 3)
		return FAX_BIT_END;
	vt_bits = 0x7e;
	vt_n = 8;
	vt_stuff = 0;
	vt_flags++;
	return v21_tx_bit();
}

/* V.21 data from T.38: the frames' octets to the audio as they come */
void T38Gw::rx_v21(const struct t38_ifp *p)
{
	if (tx_kind != GTX_V21 && next_kind != GTX_V21)
		want_tx(GTX_V21, -1, 0);        /* (its preamble lost) */
	for (s16 k = 0; k < p->nfields; k++) {
		const struct t38_field *f = &p->field[k];
		switch (f->type) {
		case T38_HDLC_DATA: {
			s16 from = in_len;
			if (in_len + f->len > GW_FRAME_MAX - 2) {
				in_lost = 1;
				break;
			}
			t38_reverse(in_frame + in_len, f->data, f->len);
			in_len = static_cast<s16>(in_len + f->len);
			/* the DIS's limits on what is there of it, then its
			   new octets out */
			dis_limit(in_frame, in_len);
			for (s16 i = from; i < in_len; i++)
				v21s.push_back(in_frame[i]);
			v21_open = 1;
			break;
		}
		case T38_HDLC_FCS_OK:
		case T38_HDLC_FCS_OK_SIG_END:
			if (!in_lost && in_len >= 3) {
				frame_seen(in_frame, in_len, 0);
				v21s.push_back(V21S_FCS_OK);
			} else if (v21_open) {
				v21s.push_back(V21S_ABORT);
			}
			v21_open = 0;
			in_len = in_lost = 0;
			if (f->type == T38_HDLC_FCS_OK_SIG_END)
				v21_end = 1;
			break;
		case T38_HDLC_FCS_BAD:
		case T38_HDLC_FCS_BAD_SIG_END:
		case T38_HDLC_SIG_END:
			in_reset();
			if (f->type != T38_HDLC_FCS_BAD)
				v21_end = 1;
			break;
		default:
			break;
		}
	}
}

/* fast data from T.38: T.4 bits, or ECM frames, into their queue */
void T38Gw::rx_fast(const struct t38_ifp *p)
{
	if (tx_kind != GTX_FAST && next_kind != GTX_FAST) {
		/* (its indicator lost) */
		s16 r = rate_of_data(p->type);
		if (r < 0)
			return;
		want_tx(GTX_FAST, r, gw_rates[r].v17 && t38_long);
		t38_long = 0;
	}
	for (s16 k = 0; k < p->nfields; k++) {
		const struct t38_field *f = &p->field[k];
		switch (f->type) {
		case T38_T4_DATA:
		case T38_T4_SIG_END:
			for (s32 b = 0; b < f->len * 8; b++)
				t4q.push_back((f->data[b / 8] >> (7 - b % 8)) & 1);
			if (f->type == T38_T4_SIG_END)
				t4_end = 1;
			break;
		case T38_HDLC_DATA:
			if (in_len + f->len <= GW_FRAME_MAX - 2) {
				t38_reverse(in_frame + in_len, f->data, f->len);
				in_len = static_cast<s16>(in_len + f->len);
			} else {
				in_lost = 1;
			}
			break;
		case T38_HDLC_FCS_OK:
		case T38_HDLC_FCS_OK_SIG_END:
			if (!in_lost && in_len >= 3)
				ecmq.push_back(GwFrame(in_frame, in_frame + in_len));
			in_len = in_lost = 0;
			if (f->type == T38_HDLC_FCS_OK_SIG_END)
				ecm_end = 1;
			break;
		case T38_HDLC_FCS_BAD:
		case T38_HDLC_FCS_BAD_SIG_END:
		case T38_HDLC_SIG_END:
			in_len = in_lost = 0;
			if (f->type != T38_HDLC_FCS_BAD)
				ecm_end = 1;
			break;
		default:
			break;
		}
	}
}

/* an IFP packet from T.38: an indicator starts a signal or a tone (no
   signal ends one), data goes into its queue */
void T38Gw::rx(const struct t38_ifp *p)
{
	s16 r, lt;
	if (p->data) {
		if (p->type == T38_DATA_V21)
			rx_v21(p);
		else
			rx_fast(p);
		return;
	}
	switch (p->type) {
	case T38_IND_NO_SIGNAL:
		/* what goes out has no more data */
		in_reset();
		if (tx_kind == GTX_V21 || next_kind == GTX_V21)
			v21_end = 1;
		if (tx_kind == GTX_FAST || next_kind == GTX_FAST) {
			ecm_end = 1;
			t4_end = 1;
		}
		if (tx_kind == GTX_CNG || tx_kind == GTX_CED)
			tx_ended();
		break;
	case T38_IND_CNG:
		if (tx_kind == GTX_NONE && next_kind == GTX_NONE) {
			tx_kind = GTX_CNG;
			tx_count = 0;
		}
		break;
	case T38_IND_CED:
		if (tx_kind == GTX_NONE && next_kind == GTX_NONE) {
			tx_kind = GTX_CED;
			tx_count = 0;
		}
		break;
	case T38_IND_V21_PREAMBLE:
		in_reset();
		want_tx(GTX_V21, -1, 0);
		break;
	default:
		r = rate_of_ind(p->type, &lt);
		if (r < 0)
			break;          /* (V.8 and V.34: not ours) */
		in_reset();
		if (rate >= 0 && gw_rates[r].mod != gw_rates[rate].mod)
			DSP_DBG("t38gw: T.38 %d bit/s, the DCS said %d\n",
				(int)gw_rates[r].bps, (int)gw_rates[rate].bps);
		want_tx(GTX_FAST, r, lt);
		t38_long = 0;
		break;
	}
}


/*
 *    the interface
 */

/* see t38_gateway.h */
T38Gw *t38gw_create(const struct t38gw_config *cfg)
{
	T38Gw *g = new (std::nothrow) T38Gw();
	if (!g)
		return nullptr;
	g->init(cfg);
	return g;
}

/* see t38_gateway.h */
void t38gw_free(T38Gw *g)
{
	if (!g)
		return;
	if (g->fast_on)
		g->fast.release();
	g->v21.release();
	delete g;
}

/* see t38_gateway.h */
void t38gw_audio(T38Gw *g, const s16 *in, s16 *out, s32 n)
{
	for (s32 i = 0; i < n; i++) {
		g->rx_sample(in ? in[i] : 0);
		float y = g->tx_sample();
		if (y > 32767)
			y = 32767;
		else if (y < -32768)
			y = -32768;
		if (out)
			out[i] = static_cast<s16>(lrintf(y));
		g->now++;
	}
}

/* see t38_gateway.h */
void t38gw_rx(T38Gw *g, const struct t38_ifp *p)
{
	g->rx(p);
}

/* see t38_gateway.h */
void t38gw_lost(T38Gw *g)
{
	g->in_lost = 1;
}

/* see t38_gateway.h */
void t38gw_get_status(T38Gw *g, struct t38gw_status *s)
{
	*s = g->st;
}

} // namespace dsp
