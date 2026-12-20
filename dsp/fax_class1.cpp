/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    fax_class1.cpp - T.31 service class 1 for the modem core:
 *                   FAX_create/FAX_process/FAX_delete and the
 *                   +FTH/+FRH/+FTM/+FRM/+FTS/+FRS commands
 *
 *    After dialing the modem behaves as if AT+FRH=3 was given, after
 *    answering it sends CED and then behaves as if AT+FTH=3 was given.
 *    Data from and to the DTE is <DLE> shielded and ends with
 *    <DLE><ETX>.  HDLC frames are passed with their two FCS octets.
 *    +FRM and +FRH give +FCERROR for a different signal before their
 *    CONNECT (+FRM: V.21's flags, which with +FAR=1 give +FRH:3 and an
 *    implied +FRH=3 instead; +FRH: a fast modulation).
 *
 *    The line is the call's audio, or T.38 (FAX_t38_start(), also in the
 *    middle of a call): the same commands and results, the signals as
 *    IFP packets (t38.h) in their time, which the samples FAX_process is
 *    given still tell.  The fast modulations' data is T.4 data, or the
 *    DTE's own HDLC (error correction mode: fax software frames the ECM
 *    blocks itself), which goes as HDLC frames: taken out of the DTE's
 *    bits, and put into the bits it is given.  With local TCF (T.38's
 *    method 1, clause 8) no TCF goes over T.38, as a gateway has it for
 *    its fax machine: the DTE's +FTM after its DCS goes in its time but
 *    is not sent, and its +FRM after a DCS gets 1.5 s of zeros made here.
 *
 *    Class 1.0 (FAX_v34()): V.8 and V.34 half-duplex (T.30 Annex F) from
 *    the start of the call, ANSam for CED and CM for CNG; then +F34: and
 *    CONNECT, and the DTE's data on the control channel or, after
 *    <DLE><pri>, the primary channel (T.31's V.34 data mode).  A remote
 *    without V.8 has class 1 as above.
 *
 */

#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>

#include "dm_types.h"
#include "bits.h"
#include "env.h"
#include "fax.h"
#include "fax_hdlc.h"
#include "t38.h"
#include "v34.h"
#include <dsplibs.h>

using namespace dsp;


#define DLE 0x10
#define ETX 0x03
#define EOT 0x04
#define SUB 0x1A
/* T.31's V.34 data mode: <DLE> and these (HylaFAX's names) */
#define V34_PRI 0x6B            /* the primary channel */
#define V34_CTRL 0x6D           /* the control channel */
#define V34_CRATE 0x6D          /* + 1: 1200 bit/s, + 2: 2400 */
#define V34_PRATE 0x6F          /* + n: n * 2400 bit/s */

#define HDLC_MAX 260            /* address, control, FIF and FCS */
#define ECM_MAX 262             /* an ECM frame (4 + 256 octets) and FCS */
#define FRAME_QUEUE 8
#define TX_BUF 16384            /* FTM data from the DTE */
#define RX_OUT 4096
/* +FTH after its CONNECT, +FTM with its buffer empty: so long without
   the DTE's data, then ERROR (T.31 8.3.3, 8.3.5) */
#define DTE_WAIT_MS 5000
/* +FRH: so long a V.21 carrier with no two flags in a row (a fast
   modulation in V.21's band), then +FCERROR (T.31 8.3.6, 8.4.1).  The
   preamble's flags come at once with the carrier */
#define FRH_OTHER_MS 500
/* +FRM: so many flags in a row on V.21 before the training (V.21's
   preamble, not the closing flags of our own echo), then +FCERROR, or
   with +FAR=1 +FRH:3 (T.31 8.3.4, 8.5.1) */
#define FRM_V21_FLAGS 3

/* T.38: data octets in a packet (V.21: 7, T.38 7.5), the tails after
   the data (HDLC, T.4) before no-signal, the ECM frames waiting to go */
#define T38_V21_MAX 7
#define T38_DATA_MAX 300
#define T38_HDLC_TAIL_MS 100
#define T38_T4_TAIL_MS 60
#define ECM_QUEUE 8

enum c1_state {
	C1_IDLE,                /* command mode, line quiet or receiving */
	C1_CED,
	C1_FTH,
	C1_FRH,
	C1_FTM,
	C1_FRM,
	C1_FTS,
	C1_FRS,
	C1_V8,                  /* class 1.0: V.8 and V.34's start-up */
	C1_V34,                 /* class 1.0: V.34's data mode */
};

/* T.38: what is going out, and where it is */
enum t38_kind { TK_NONE, TK_V21, TK_FAST };
enum t38_step { TS_TRAIN, TS_DATA, TS_TAIL };
/* FTM's data: not known yet, T.4 data, the DTE's HDLC */
enum t38_fmode { FMODE_UNKNOWN, FMODE_T4, FMODE_HDLC };

struct rx_frame {
	u8 data[HDLC_MAX];
	s16 len;
	s16 ok;
};

struct ecm_frame {
	u8 data[ECM_MAX];
	s16 len;
	s16 ok;
};

/* class 1.0: a frame from the DTE for the V.34 modem (no FCS) */
struct v34_frame {
	u8 data[ECM_MAX - 2];
	s16 len;
};

struct Fax : HdlcTx<Fax, HDLC_MAX - 2, HdlcV21>,
	     HdlcTx<Fax, ECM_MAX - 2, HdlcEcm>,
	     HdlcRx<Fax, HDLC_MAX, HdlcV21>,
	     HdlcRx<Fax, ECM_MAX, HdlcEcm> {
	/* the receivers: V.21's frames, and (T.38) the DTE's ECM frames */
	using V21Rx = HdlcRx<Fax, HDLC_MAX, HdlcV21>;
	using EcmRx = HdlcRx<Fax, ECM_MAX, HdlcEcm>;
	using V21Tx = HdlcTx<Fax, HDLC_MAX - 2, HdlcV21>;
	using EcmTx = HdlcTx<Fax, ECM_MAX - 2, HdlcEcm>;

	struct modem *modem;
	s32 srate;
	u32 caller;
	enum c1_state state;
	s32 count;
	s32 duration;

	s16 status[4];
	s16 nstatus;

	/* transmitter */
	FaxTx tx;
	s16 tx_on;
	enum fax_mod tx_mod;            /* FTM's */
	s16 tx_short;

	/* bytes from the DTE */
	s16 dle;
	s16 eod;                /* <DLE><ETX> seen */
	u8 buf[TX_BUF];         /* FTM data ring */
	s16 head, tail;
	s16 byte, nbits;

	/* the next frame for the HDLC transmitter (FTH) */
	u8 hframe[HDLC_MAX - 2];
	s16 hlen;               /* bytes of the frame being built */
	s16 hready;             /* frame complete, waiting to be sent */
	/* samples that +FTH or +FTM waited for the DTE's data (DTE_WAIT_MS);
	   ftm_data: +FTM's first data came (ones go out before it) */
	s32 dte_idle;
	s16 ftm_data;

	/* receiver */
	FaxRx rx;
	s16 rx_on;
	enum fax_mod rx_mod;
	FaxRxMemory rx_mem;    /* for V.17 short trains */
	s16 rx_trained;
	s16 rx_carrier;
	s32 rx_quiet;           /* samples of silence (FRS) */
	f32 in_power;
	/* +FRM: V.21 channel 2 heard as well until the training, for its
	   flags (T.31 8.3.4): a different signal */
	FaxRx vrx;
	s16 vrx_on;
	s16 far_on;             /* +FAR=1: adaptive reception (8.5.1) */

	/* the caller's CNG (6.6/T.31: 4.2/T.30, 0.5 s of 1100 Hz every 3.5
	   s) in its first +FRH, until the answerer's flags come: samples
	   into it, or -1 when off */
	s32 cng_n;

	/* frames from the HDLC receiver */
	s32 rflags;             /* flags seen with the carrier on */
	s16 flag_run;           /* flags in a row, the last ones (0: one
				   alone; V.21's preamble, not chance bits) */
	s32 v21_noflag;         /* +FRH: samples of V.21's carrier with no
				   flags in a row */
	struct rx_frame frames[FRAME_QUEUE];
	s16 fhead, ftail;
	s16 frh_connected;

	/* FRM byte assembly and output to the DTE */
	s16 rbyte, rbitn;
	char out[RX_OUT + 8];
	s16 nout;

	/* T.38 */
	s16 t38;                        /* the line is T.38 */
	void (*t38_tx)(void *ctx, const void *ifp);
	void *t38_ctx;
	s32 t38_max;                    /* data octets in a packet */
	s16 t38_last_ind;
	/* sending */
	enum t38_kind t38_kind;
	enum t38_step t38_step;
	enum fax_mod t38_mod;
	s16 t38_long;                   /* long training */
	s32 t38_wait;                   /* samples left of the step */
	s32 t38_acc;                    /* bit time, in 1/srate */
	s16 t38_due;                    /* octets the line has had time for */
	s16 t38_debt;                   /* octets of time owed (an FCS) */
	s16 t38_close;                  /* FTH: no more frames */
	s16 t38_sent;                   /* FTH: frames out */
	u8 t38_hbuf[HDLC_MAX];          /* FTH: the frame going out, the
					   T.38 way round */
	s16 t38_hlen, t38_hpos;         /* its length, -1: none */
	s16 t38_final;
	enum t38_fmode t38_fmode;
	struct ecm_frame ecm_q[ECM_QUEUE];      /* FTM: the DTE's frames */
	s16 eq_head, eq_tail;
	s16 eq_pos;                     /* octets of the first one out */
	/* receiving */
	s16 t38_rx_v21;                 /* V.21 frames are taken */
	s16 t38_sig;                    /* a signal is on */
	s16 t38_v21_sig;                /* V.21's, since its preamble */
	u8 t38_rframe[HDLC_MAX];        /* the V.21 frame coming in */
	s16 t38_rlen;
	s16 t38_rover;
	s16 t38_rlost;                  /* a packet of it lost */
	u8 t38_eframe[ECM_MAX];         /* FRM: an ECM frame coming in */
	s16 t38_elen;
	s16 t38_eover;
	s16 t38_elost;                  /* a packet of it lost */
	s16 t38_hdlc_out;               /* FRM: the DTE has had flags */
	s16 t38_ones;                   /* FRM: ones in a row to the DTE */
	/* T.38's data rate management method 1 (localTCF, T.38 clause 8):
	   no TCF over T.38, the engine is the DTE's gateway for it */
	s16 t38_local_tcf;
	s16 t38_dcs_out;                /* FTH: the DTE's last frame a DCS */
	s16 t38_mute;                   /* FTM: the DTE's TCF, none of it
					   sent */
	s16 t38_dcs_in;                 /* FRH: the last frame to the DTE
					   a DCS */
	s32 tcf_wait;                   /* FRM: a TCF made here, its
					   training's samples left, */
	s32 tcf_bits;                   /* its zeros left (0: none), */
	s32 tcf_acc;                    /* their bit time, in 1/srate */

	/* class 1.0: V.34 half-duplex */
	V34Hdx *hdx;
	s16 v34_on;                     /* its control channel has been up */
	s16 v34_eot;                    /* the DTE's <DLE><EOT> */
	struct v34_frame ccq[FRAME_QUEUE];      /* the DTE's frames for */
	s16 cc_head, cc_tail;                   /* the control channel */
	s16 cc_idle;                    /* flags going out (no frame) */
	struct v34_frame priq[ECM_QUEUE];       /* and the primary one */
	s16 pri_head, pri_tail;
	s16 dte_pri;                    /* the DTE's frames are the primary
					   channel's (<DLE><pri>) */
	s16 pri_req;                    /* it asked: once our frames are out */
	s16 pri_end;                    /* <DLE><ctrl>: after the frames */
	struct v34_frame vframe;        /* the DTE's frame coming */
	s16 vdle;

	void v34_start();
	void v34_drop();
	void v34_process(const s16 *in, s16 *out, s32 n);
	void v34_read_dte();
	void v34_out_frame(const u8 *d, s16 len);
	void v34_out_code(u8 c);
	s16 v34_get_bit(s16 primary);
	void v34_put_bit(s16 primary, s16 bit);
	void v34_event(s16 ev);
	s16 hdlc_tx_next(HdlcEcm, u8 *frame, s16 max);

	void report_status(s16 status_);
	void out_flush();
	void out_byte(u8 c);
	void out_end();
	void stop_tx();
	void stop_rx();
	s16 hdlc_tx_next(HdlcV21, u8 *frame, s16 max);
	void hdlc_rx_frame(HdlcV21, const u8 *d, s16 len, bool whole);
	void hdlc_rx_frame(HdlcEcm, const u8 *d, s16 len, bool whole);
	void read_dte();
	void fth_close();
	bool fth_closing() const;
	bool fth_waiting() const;
	void dte_timeout();
	void start_tx(enum fax_mod mod, s16 short_train, fax_get_bit_t get_bit);
	s16 start_rx(enum fax_mod mod, s16 short_train, fax_put_bit_t put_bit);
	void set_state(enum c1_state s);
	void begin_fth();
	void begin_frh();
	void listen_v21();
	void begin_ftm(enum fax_mod mod, s16 short_train);
	s16 begin_frm(enum fax_mod mod, s16 short_train);
	s16 frm_listen(enum fax_mod mod, s16 short_train);
	void stop_vrx();
	void frm_v21();
	void other_signal();
	void t38_signal(s16 mod);
	void queue_frame(const u8 *d, s16 len, s16 ok);

	/* T.38 */
	void t38_ind(s16 ind);
	void t38_data(s16 ftype, const u8 *d, s16 n, s16 end);
	void t38_tx_start(enum t38_kind kind, enum fax_mod mod, s16 long_train);
	void t38_tx_stop();
	void t38_tail(s16 ms);
	void t38_tx_sample();
	void t38_flush();
	void t38_flush_v21();
	void t38_flush_fast();
	void t38_send_ecm();
	void t38_rx(const struct t38_ifp *p);
	void t38_rx_fast(const struct t38_ifp *p);
	void t38_v21_end();
	void t38_fast_end();
	void t38_tcf_sample();
	void out_bit(s16 bit);
	void out_flag();
	void out_hdlc_frame(const u8 *d, s16 n, s16 ok);
};


/*
 *    helpers
 */

/* queue a FAX_STATUS_* result for FAX_process to return (4 at most) */
void Fax::report_status(s16 status_)
{
	if (nstatus < 4)
		status[nstatus++] = status_;
}

/* the data gathered for the DTE out to the tty */
void Fax::out_flush()
{
	if (nout) {
		modem_send_to_tty(modem, out, nout);
		nout = 0;
	}
}

/* a byte to the DTE, a <DLE> doubled */
void Fax::out_byte(u8 c)
{
	if (nout >= RX_OUT)
		out_flush();
	if (c == DLE)
		out[nout++] = DLE;
	out[nout++] = c;
}

/* <DLE><ETX>, the end of the data, and everything out (but after a
   CONNECT FAX_process is yet to report: T.38's data can end in the
   packet that started it) */
void Fax::out_end()
{
	out[nout++] = DLE;
	out[nout++] = ETX;
	if (!nstatus || status[0] != FAX_STATUS_CONNECT)
		out_flush();
}

/* the transmitter off at once */
void Fax::stop_tx()
{
	tx_on = 0;
	if (t38)
		t38_tx_stop();
}

/* the receiver off, its V.17 equalizer kept for a later short train
   (T.38: V.21 frames no longer taken) */
void Fax::stop_rx()
{
	if (rx_on) {
		rx.save(&rx_mem);
		rx.release();
	}
	rx_on = 0;
	rx_trained = 0;
	t38_rx_v21 = 0;
	stop_vrx();
}

/* +FRM's V.21 receiver off */
void Fax::stop_vrx()
{
	if (vrx_on)
		vrx.release();
	vrx_on = 0;
}

/* a received V.21 frame (with its FCS) into the queue, unless full */
void Fax::queue_frame(const u8 *d, s16 len, s16 ok)
{
	struct rx_frame *fr;

	if ((fhead + 1) % FRAME_QUEUE == ftail)
		return;                         /* queue full */
	fr = &frames[fhead];
	fr->len = len;
	memcpy(fr->data, d, len);
	fr->ok = ok;
	DSP_DBG("fax: hdlc frame %d bytes, %s\n", fr->len, fr->ok ? "ok" : "bad fcs");
	fhead = (fhead + 1) % FRAME_QUEUE;
}


/*
 *    HDLC transmitter
 */

/* the HDLC transmitter's next frame for +FTH, the DTE's (1 s of flags
   before the first one, at least 8 flag bits between them, closing flags
   after the final one, the P/F bit set).  A frame going out lets the DTE
   send the next one */
s16 Fax::hdlc_tx_next(HdlcV21, u8 *frame, s16 /* max: hframe's size */)
{
	s16 n = hlen;

	if (hdx) {
		/* class 1.0: the control channel's next frame, else flags */
		if (cc_tail == cc_head) {
			cc_idle = 1;
			return 0;
		}
		n = ccq[cc_tail].len;
		memcpy(frame, ccq[cc_tail].data, n);
		cc_tail = (cc_tail + 1) % FRAME_QUEUE;
		cc_idle = 0;
		return n;
	}

	if (!hready)
		return 0;
	memcpy(frame, hframe, n);
	hready = 0;
	hlen = 0;
	/* the DTE may send the next frame now */
	if (n >= 2 && (frame[1] & 0x10))
		V21Tx::hdlc_tx_close();
	else
		report_status(FAX_STATUS_CONNECT);
	return n;
}

/* no more frames for +FTH (an empty frame from the DTE) */
void Fax::fth_close()
{
	if (t38)
		t38_close = 1;
	else
		V21Tx::hdlc_tx_close();
}

/* the frames for +FTH are over */
bool Fax::fth_closing() const
{
	return t38 ? t38_close : V21Tx::hdlc_tx_closing();
}


/*
 *    HDLC receiver
 */

/* a flag from the HDLC receiver (+FRH), with what came before it: into
   the queue if whole octets, at least 4, with its FCS checked */
void Fax::hdlc_rx_frame(HdlcV21, const u8 *d, s16 len, bool whole)
{
	if (hdx && v34_on) {
		/* class 1.0: the control channel's frames to the DTE */
		if (whole && len >= 4 && hdlc_fcs(d, len) == HDLC_FCS_GOOD)
			v34_out_frame(d, len);
		return;
	}
	rflags++;
	if (whole && !len)
		flag_run++;
	else
		flag_run = 0;
	/* (+FRM's V.21 receiver looks for the flags only: the bits of a
	   fast modulation give frames by chance) */
	if (!whole || len < 4 || state == C1_FRM)
		return;
	queue_frame(d, len, hdlc_fcs(d, len) == HDLC_FCS_GOOD);
}


/*
 *    FTM / FRM data
 */

/* FaxTx callback for +FTM: the DTE's bytes, the lowest bit first; zeros
   when it falls behind, FAX_BIT_END once <DLE><ETX> came */
static s16 ftm_get_bit(void *ctx)
{
	Fax *f = static_cast<Fax*>(ctx);
	s16 bit;

	if (!f->nbits) {
		if (f->head == f->tail) {
			if (f->eod)
				return FAX_BIT_END;
			/* ones until the first data (T.31 8.3.3), then
			   zeros (underrun: fill) */
			return f->ftm_data ? 0 : 1;
		}
		f->ftm_data = 1;
		f->byte = f->buf[f->tail];
		f->tail = (f->tail + 1) % TX_BUF;
		f->nbits = 8;
	}
	bit = f->byte & 1;
	f->byte >>= 1;
	f->nbits--;
	return bit;
}

/* FaxRx callback for +FRM: bytes to the DTE, the first bit lowest */
static void frm_put_bit(void *ctx, s16 bit)
{
	Fax *f = static_cast<Fax*>(ctx);

	/* the receiver passes on bits once it is trained; the CONNECT is
	   reported by the time they reach the DTE */
	if (f->state != C1_FRM)
		return;
	f->out_bit(bit);
}

/* a bit to the DTE (+FRM), the first of an octet lowest */
void Fax::out_bit(s16 bit)
{
	rbyte |= (bit & 1) << rbitn;
	if (++rbitn == 8) {
		out_byte(rbyte);
		rbyte = 0;
		rbitn = 0;
	}
}

/* DTE data for FTM / FTH, with the <DLE> codes taken out, a character at
   a time: nothing after <DLE><ETX> is taken, so the next frame waits
   until this one goes out, and what follows the last one (or FTM's data)
   is left for the commands.  FTH: an empty frame (<DLE><ETX> alone) ends
   the transmission with OK (8.3.5/T.31); a frame longer than HDLC_MAX - 2
   octets loses the rest */
void Fax::read_dte()
{
	char ch;

	if (eod)
		return;
	for (;;) {
		u8 c;
		if (state == C1_FTM ?
		    (head + 1) % TX_BUF == tail :
		    hready || fth_closing())
			return;
		if (modem_recv_from_tty(modem, &ch, 1) != 1)
			return;
		c = ch;
		if (dle) {
			dle = 0;
			if (c == ETX) {
				if (state == C1_FTM)
					eod = 1;
				else if (hlen)
					hready = 1;
				else
					fth_close();
				return;
			}
			if (c != DLE)
				continue;
		} else if (c == DLE) {
			dle = 1;
			continue;
		}
		if (state == C1_FTM) {
			buf[head] = c;
			head = (head + 1) % TX_BUF;
		} else if (hlen < HDLC_MAX - 2)
			hframe[hlen++] = c;
	}
}


/*
 *    T.38: sending
 */

/* n octets of in into out (they may be the same), each one's bits the
   other way round: T.38's octets have the first bit on the line at the
   top, the DTE's and T.30's at the bottom (t38.h's t38_reverse(), which
   is in the T.30 library) */
static void flip_octets(u8 *out, const u8 *in, s16 n)
{
	s16 i;
	for (i = 0; i < n; i++) {
		u16 c = in[i];
		c = (c & 0xf0) >> 4 | (c & 0x0f) << 4;
		c = (c & 0xcc) >> 2 | (c & 0x33) << 2;
		c = (c & 0xaa) >> 1 | (c & 0x55) << 1;
		out[i] = static_cast<u8>(c);
	}
}

/* a fast modulation's T.38 data type, its indicator (long or short
   training) and training time */
static s16 mod_t38_data(enum fax_mod mod)
{
	switch (mod) {
	case FM_V27_2400:  return T38_DATA_V27_2400;
	case FM_V27_4800:  return T38_DATA_V27_4800;
	case FM_V29_7200:  return T38_DATA_V29_7200;
	case FM_V29_9600:  return T38_DATA_V29_9600;
	case FM_V17_7200:  return T38_DATA_V17_7200;
	case FM_V17_9600:  return T38_DATA_V17_9600;
	case FM_V17_12000: return T38_DATA_V17_12000;
	case FM_V17_14400: return T38_DATA_V17_14400;
	default:           return T38_DATA_V21;
	}
}

/* T.38's indicator for the training of mod (V.17: long_train or
   short) */
static s16 mod_t38_ind(enum fax_mod mod, s16 long_train)
{
	switch (mod) {
	case FM_V21:       return T38_IND_V21_PREAMBLE;
	case FM_V27_2400:  return T38_IND_V27_2400;
	case FM_V27_4800:  return T38_IND_V27_4800;
	case FM_V29_7200:  return T38_IND_V29_7200;
	case FM_V29_9600:  return T38_IND_V29_9600;
	case FM_V17_7200:  return T38_IND_V17_7200_SHORT + long_train;
	case FM_V17_9600:  return T38_IND_V17_9600_SHORT + long_train;
	case FM_V17_12000: return T38_IND_V17_12000_SHORT + long_train;
	case FM_V17_14400: return T38_IND_V17_14400_SHORT + long_train;
	default:           return T38_IND_NO_SIGNAL;
	}
}

/* the carrier of T.38's indicator ind (enum fax_mod; FM_NONE: V.33,
   which class 1 has no code for), or -1 for none (no-signal, the tones,
   V.8 and V.34) */
static s16 t38_ind_mod(s16 ind)
{
	switch (ind) {
	case T38_IND_V21_PREAMBLE:      return FM_V21;
	case T38_IND_V27_2400:          return FM_V27_2400;
	case T38_IND_V27_4800:          return FM_V27_4800;
	case T38_IND_V29_7200:          return FM_V29_7200;
	case T38_IND_V29_9600:          return FM_V29_9600;
	case T38_IND_V17_7200_SHORT:
	case T38_IND_V17_7200_LONG:     return FM_V17_7200;
	case T38_IND_V17_9600_SHORT:
	case T38_IND_V17_9600_LONG:     return FM_V17_9600;
	case T38_IND_V17_12000_SHORT:
	case T38_IND_V17_12000_LONG:    return FM_V17_12000;
	case T38_IND_V17_14400_SHORT:
	case T38_IND_V17_14400_LONG:    return FM_V17_14400;
	case T38_IND_V33_12000:
	case T38_IND_V33_14400:         return FM_NONE;
	default:                        return -1;
	}
}

/* the carrier of T.38's data type (as t38_ind_mod()), when the packet p
   has data octets (not only the end of a frame or of the signal) */
static s16 t38_data_mod(const struct t38_ifp *p)
{
	s16 k, any = 0;

	for (k = 0; k < p->nfields; k++)
		if ((p->field[k].type == T38_HDLC_DATA ||
		     p->field[k].type == T38_T4_DATA) && p->field[k].len > 0)
			any = 1;
	if (!any)
		return -1;
	switch (p->type) {
	case T38_DATA_V21:              return FM_V21;
	case T38_DATA_V27_2400:         return FM_V27_2400;
	case T38_DATA_V27_4800:         return FM_V27_4800;
	case T38_DATA_V29_7200:         return FM_V29_7200;
	case T38_DATA_V29_9600:         return FM_V29_9600;
	case T38_DATA_V17_7200:         return FM_V17_7200;
	case T38_DATA_V17_9600:         return FM_V17_9600;
	case T38_DATA_V17_12000:        return FM_V17_12000;
	case T38_DATA_V17_14400:        return FM_V17_14400;
	case T38_DATA_V33_12000:
	case T38_DATA_V33_14400:        return FM_NONE;
	default:                        return -1;
	}
}

/* the ms of mod's training (V.17: long_train or short), for T.38 */
static s16 mod_train_ms(enum fax_mod mod, s16 long_train)
{
	switch (mod) {
	case FM_V21:       return 1000;         /* the flags before the
						   first frame */
	case FM_V27_2400:  return 943;
	case FM_V27_4800:  return 708;
	case FM_V29_7200:
	case FM_V29_9600:  return 234;
	default:           return long_train ? 1393 : 142;
	}
}

/* an indicator, unless it is the last one sent */
void Fax::t38_ind(s16 ind)
{
	struct t38_ifp p;

	if (t38_mute || ind == t38_last_ind)
		return;
	t38_last_ind = ind;
	zero(p);
	p.type = ind;
	if (t38_tx)
		t38_tx(t38_ctx, &p);
}

/* a data packet of the transmission's modulation: n octets as field
   type ftype (none if n is 0), then end, a field without data (-1:
   none) */
void Fax::t38_data(s16 ftype, const u8 *d, s16 n, s16 end)
{
	struct t38_ifp p;

	if (t38_mute)
		return;
	zero(p);
	p.data = 1;
	p.type = t38_kind == TK_V21 ? T38_DATA_V21 : mod_t38_data(t38_mod);
	if (n > 0) {
		p.field[p.nfields].type = ftype;
		p.field[p.nfields].data = d;
		p.field[p.nfields++].len = n;
	}
	if (end >= 0)
		p.field[p.nfields++].type = end;
	t38_last_ind = -1;
	if (t38_tx)
		t38_tx(t38_ctx, &p);
}

/* a transmission (V.21 HDLC, or a fast modulation) starting: its
   indicator now, its data once the training (V.21: the flags) has had
   its time; the V.21 receiver off */
void Fax::t38_tx_start(enum t38_kind kind, enum fax_mod mod, s16 long_train)
{
	/* (local TCF: the FTM after a DCS is the DTE's TCF, which goes in
	   its time but not over T.38; the far end's frames are taken
	   meanwhile, as its CFR may come before the TCF's end) */
	t38_mute = kind == TK_FAST && t38_local_tcf && t38_dcs_out;
	t38_dcs_out = 0;
	t38_rx_v21 = t38_mute;
	t38_kind = kind;
	t38_mod = kind == TK_V21 ? FM_V21 : mod;
	t38_long = long_train;
	t38_ind(mod_t38_ind(t38_mod, long_train));
	t38_step = TS_TRAIN;
	t38_wait = ms2samples(mod_train_ms(t38_mod, long_train), srate);
	t38_acc = 0;
	t38_due = t38_debt = 0;
	t38_close = 0;
	t38_sent = 0;
	t38_hpos = -1;
	t38_fmode = FMODE_UNKNOWN;
	eq_head = eq_tail = eq_pos = 0;
	EcmRx::hdlc_rx_reset();
}

/* the transmission stopped where it is (no-signal) */
void Fax::t38_tx_stop()
{
	if (t38_kind != TK_NONE)
		t38_ind(T38_IND_NO_SIGNAL);
	t38_kind = TK_NONE;
	t38_mute = 0;
}

/* the data is over: ms of tail, then no-signal and the OK */
void Fax::t38_tail(s16 ms)
{
	t38_step = TS_TAIL;
	t38_wait = ms2samples(ms, srate);
	t38_due = 0;
}

/* a sample's time of the transmission: the training, the data's bit
   time (the octets the line has had time for), the tail */
void Fax::t38_tx_sample()
{
	switch (t38_step) {
	case TS_TRAIN:
		if (--t38_wait <= 0)
			t38_step = TS_DATA;
		break;
	case TS_DATA:
		t38_acc += fax_mod_bps(t38_mod);
		if (t38_acc >= 8L * srate) {
			t38_acc -= 8L * srate;
			if (t38_debt)
				t38_debt--;
			else if (t38_due < 4 * T38_DATA_MAX)
				t38_due++;
		}
		break;
	case TS_TAIL:
		if (--t38_wait <= 0) {
			t38_ind(T38_IND_NO_SIGNAL);
			t38_kind = TK_NONE;
			t38_mute = 0;
			if (state == C1_FTH || state == C1_FTM) {
				set_state(C1_IDLE);
				report_status(FAX_STATUS_OK);
			}
		}
		break;
	}
}

/* the octets due, in packets */
void Fax::t38_flush()
{
	if (t38_kind == TK_NONE || t38_step != TS_DATA)
		return;
	if (t38_kind == TK_V21)
		t38_flush_v21();
	else
		t38_flush_fast();
}

/* +FTH: the DTE's frames as they come, an octet each 8/300 s, a frame's
   end with fcs-OK (and sig-end after the final one); a frame taken lets
   the DTE send the next (CONNECT), as on the audio */
void Fax::t38_flush_v21()
{
	while (t38_due > 0) {
		s16 n, left;
		if (t38_hpos < 0) {
			if (hready) {
				t38_hlen = hlen;
				flip_octets(t38_hbuf, hframe, hlen);
				t38_final = hlen >= 2 && (hframe[1] & 0x10);
				t38_dcs_out = hlen >= 3 &&
					(hframe[2] & 0xfe) == 0x82;
				hready = 0;
				hlen = 0;
				t38_hpos = 0;
				if (!t38_final)
					report_status(FAX_STATUS_CONNECT);
			} else if (t38_close) {
				/* an empty frame: the end */
				t38_data(0, nullptr, 0, T38_HDLC_SIG_END);
				t38_tail(T38_HDLC_TAIL_MS);
				return;
			} else {
				/* the DTE's next frame not here yet: flags */
				t38_due = 0;
				return;
			}
		}
		left = t38_hlen - t38_hpos;
		n = t38_due < T38_V21_MAX ? t38_due : T38_V21_MAX;
		if (n < left) {
			t38_data(T38_HDLC_DATA, t38_hbuf + t38_hpos, n, -1);
			t38_hpos += n;
			t38_due -= n;
			continue;
		}
		t38_data(T38_HDLC_DATA, t38_hbuf + t38_hpos, left,
			 t38_final ? T38_HDLC_FCS_OK_SIG_END : T38_HDLC_FCS_OK);
		t38_due -= left;
		t38_debt = 3;           /* its FCS and a flag */
		t38_hpos = -1;
		t38_sent++;
		if (t38_final) {
			t38_tail(T38_HDLC_TAIL_MS);
			return;
		}
	}
}

/* +FTM: the DTE's octets at the modulation's rate: T.4 data (the
   octets the T.38 way round), or, if they start with HDLC flags, its
   HDLC frames taken out of them; the end after <DLE><ETX> */
void Fax::t38_flush_fast()
{
	u8 d[T38_DATA_MAX];
	s16 max = t38_max < T38_DATA_MAX ? t38_max : T38_DATA_MAX;

	if (t38_fmode == FMODE_UNKNOWN) {
		s16 avail = (head - tail + TX_BUF) % TX_BUF;
		if (avail >= 2)
			t38_fmode = buf[tail] == 0x7e &&
				buf[(tail + 1) % TX_BUF] == 0x7e ?
				FMODE_HDLC : FMODE_T4;
		else if (eod)
			t38_fmode = FMODE_T4;
		else
			return;
	}
	while (t38_due > 0) {
		s16 n = 0, ended;
		while (n < max && n < t38_due && head != tail) {
			d[n++] = buf[tail];
			tail = (tail + 1) % TX_BUF;
		}
		ended = eod && head == tail;
		if (!n && !ended) {
			/* the DTE behind: nothing goes for now */
			t38_due = 0;
			return;
		}
		t38_due -= n;
		if (t38_fmode == FMODE_T4) {
			flip_octets(d, d, n);
			t38_data(ended ? T38_T4_SIG_END : T38_T4_DATA, d, n, -1);
		} else {
			s16 i, k;
			for (i = 0; i < n; i++)
				for (k = 0; k < 8; k++)
					EcmRx::hdlc_rx_bit((d[i] >> k) & 1);
			t38_send_ecm();
			if (ended)
				t38_data(0, nullptr, 0, T38_HDLC_SIG_END);
		}
		if (ended) {
			t38_tail(t38_fmode == FMODE_T4 ? T38_T4_TAIL_MS :
				 T38_HDLC_TAIL_MS);
			return;
		}
	}
}

/* the DTE's HDLC (+FTM): a frame out of its bits, at a flag (whole
   octets, at least the address, control and FCS) */
void Fax::hdlc_rx_frame(HdlcEcm, const u8 *d, s16 len, bool whole)
{
	struct ecm_frame *fr;

	if (hdx) {
		/* class 1.0: the primary channel's frames to the DTE */
		if (whole && len >= 4 && hdlc_fcs(d, len) == HDLC_FCS_GOOD)
			v34_out_frame(d, len);
		return;
	}
	if (!whole || len < 4)
		return;
	if ((eq_head + 1) % ECM_QUEUE == eq_tail)
		return;
	fr = &ecm_q[eq_head];
	fr->len = len - 2;
	flip_octets(fr->data, d, fr->len);
	fr->ok = hdlc_fcs(d, len) == HDLC_FCS_GOOD;
	eq_head = (eq_head + 1) % ECM_QUEUE;
}

/* the DTE's frames that came out of its bits, each in packets, its end
   fcs-OK (fcs-BAD if the DTE's FCS was wrong) */
void Fax::t38_send_ecm()
{
	s16 max = t38_max < T38_DATA_MAX ? t38_max : T38_DATA_MAX;

	while (eq_tail != eq_head) {
		struct ecm_frame *fr = &ecm_q[eq_tail];
		s16 left = fr->len - eq_pos;
		if (left > max) {
			t38_data(T38_HDLC_DATA, fr->data + eq_pos, max, -1);
			eq_pos += max;
			continue;
		}
		t38_data(T38_HDLC_DATA, fr->data + eq_pos, left,
			 fr->ok ? T38_HDLC_FCS_OK : T38_HDLC_FCS_BAD);
		eq_pos = 0;
		eq_tail = (eq_tail + 1) % ECM_QUEUE;
	}
}


/*
 *    T.38: receiving
 */

/* V.21's signal over (sig-end, no-signal) */
void Fax::t38_v21_end()
{
	t38_sig = 0;
	t38_v21_sig = 0;
	t38_rlen = 0;
	t38_rover = 0;
	t38_rlost = 0;
}

/* a fast modulation's signal over: FRM's data ends (closing flags after
   HDLC), NO CARRIER */
void Fax::t38_fast_end()
{
	t38_sig = 0;
	if (state != C1_FRM || !rx_trained || tcf_bits)
		return;
	if (t38_hdlc_out) {
		out_flag();
		out_flag();
	}
	out_end();
	set_state(C1_IDLE);
	report_status(FAX_STATUS_NOCARRIER);
	rx_trained = 0;
}

/* a flag to the DTE (+FRM, ECM), its bits unstuffed */
void Fax::out_flag()
{
	s16 k;
	for (k = 0; k < 8; k++)
		out_bit((0x7e >> k) & 1);
	t38_ones = 0;
}

/* an ECM frame to the DTE as HDLC (+FRM): flags first, then the frame
   (its octets back the line's way round) with its FCS and the stuffed
   zeros, then a flag; a bad one with its FCS spoilt */
void Fax::out_hdlc_frame(const u8 *d, s16 n, s16 ok)
{
	u8 fr[ECM_MAX];
	u16 crc;
	s16 i, k;

	if (!t38_hdlc_out) {
		for (i = 0; i < 4; i++)
			out_flag();
		t38_hdlc_out = 1;
	}
	flip_octets(fr, d, n);
	crc = hdlc_fcs(fr, n) ^ 0xffff;
	if (!ok)
		crc ^= 0x5a5a;
	fr[n] = crc & 0xff;
	fr[n + 1] = crc >> 8;
	for (i = 0; i < n + 2; i++)
		for (k = 0; k < 8; k++) {
			s16 bit = (fr[i] >> k) & 1;
			out_bit(bit);
			if (bit) {
				if (++t38_ones == 5) {
					out_bit(0);
					t38_ones = 0;
				}
			} else {
				t38_ones = 0;
			}
		}
	out_flag();
}

/* data of a fast modulation: to the DTE while +FRM waits for it or
   takes it (its first data the CONNECT), T.4 octets as they are, HDLC
   frames as bits */
void Fax::t38_rx_fast(const struct t38_ifp *p)
{
	s16 k;

	for (k = 0; k < p->nfields; k++) {
		const struct t38_field *fl = &p->field[k];
		s16 take = state == C1_FRM && !tcf_bits;
		if (take && !rx_trained && fl->type != T38_HDLC_SIG_END &&
		    fl->type != T38_T4_SIG_END) {
			rx_trained = 1;
			t38_rx_v21 = 0;         /* (frm_listen()) */
			rbyte = rbitn = 0;
			t38_hdlc_out = 0;
			t38_ones = 0;
			/* (t38_elost stays: a lost packet since the
			   training may have held this data) */
			t38_elen = t38_eover = 0;
			report_status(FAX_STATUS_CONNECT);
		}
		switch (fl->type) {
		case T38_T4_DATA:
		case T38_T4_SIG_END:
			if (take && rx_trained) {
				s32 i;
				for (i = 0; i < fl->len; i++) {
					u8 c;
					flip_octets(&c, fl->data + i, 1);
					out_byte(c);
				}
			}
			if (fl->type == T38_T4_SIG_END)
				t38_fast_end();
			break;
		case T38_HDLC_DATA:
			if (t38_elen + fl->len <= ECM_MAX - 2) {
				memcpy(t38_eframe + t38_elen, fl->data, fl->len);
				t38_elen += fl->len;
			} else {
				t38_eover = 1;
			}
			break;
		case T38_HDLC_FCS_OK:
		case T38_HDLC_FCS_BAD:
		case T38_HDLC_FCS_OK_SIG_END:
		case T38_HDLC_FCS_BAD_SIG_END:
			if (take && rx_trained && t38_elen >= 2 && !t38_eover)
				out_hdlc_frame(t38_eframe, t38_elen,
					       !t38_elost &&
					       (fl->type == T38_HDLC_FCS_OK ||
						fl->type ==
						T38_HDLC_FCS_OK_SIG_END));
			t38_elen = t38_eover = t38_elost = 0;
			if (fl->type == T38_HDLC_FCS_OK_SIG_END ||
			    fl->type == T38_HDLC_FCS_BAD_SIG_END)
				t38_fast_end();
			break;
		case T38_HDLC_SIG_END:
			t38_elen = t38_eover = t38_elost = 0;
			t38_fast_end();
			break;
		default:
			break;
		}
	}
}

/* a sample's time of the TCF made here (+FRM after a DCS, local TCF):
   the training's time, the CONNECT, its zeros to the DTE at the
   modulation's rate for 1.5 s, then the carrier's end (NO CARRIER) */
void Fax::t38_tcf_sample()
{
	if (tcf_wait > 0) {
		if (--tcf_wait > 0)
			return;
		rx_trained = 1;
		t38_rx_v21 = 0;
		rbyte = rbitn = 0;
		report_status(FAX_STATUS_CONNECT);
		return;
	}
	for (tcf_acc += fax_mod_bps(rx_mod); tcf_acc >= srate && tcf_bits > 0;
	     tcf_acc -= srate) {
		out_bit(0);
		tcf_bits--;
	}
	if (tcf_bits > 0)
		return;
	out_end();
	set_state(C1_IDLE);
	report_status(FAX_STATUS_NOCARRIER);
	rx_trained = 0;
}

/* an IFP packet that came: the signals on and off, V.21 frames into
   the queue (while FRH takes them), the fast modulations' data to FRM */
void Fax::t38_rx(const struct t38_ifp *p)
{
	s16 k;

	if (!p->data) {
		switch (p->type) {
		case T38_IND_NO_SIGNAL:
			t38_sig = 0;
			t38_v21_end();
			t38_fast_end();
			break;
		case T38_IND_V21_PREAMBLE:
			t38_sig = 1;
			t38_v21_sig = 1;
			t38_rlen = t38_rover = t38_rlost = 0;
			break;
		default:
			t38_sig = 1;
			/* (a fast training: a loss before it is not in its
			   frames) */
			if ((p->type >= T38_IND_V27_2400 &&
			     p->type <= T38_IND_V17_14400_LONG) ||
			    p->type == T38_IND_V33_12000 ||
			    p->type == T38_IND_V33_14400)
				t38_elost = 0;
			break;
		}
		t38_signal(t38_ind_mod(p->type));
		return;
	}
	t38_sig = 1;
	t38_signal(t38_data_mod(p));
	if (p->type != T38_DATA_V21) {
		t38_rx_fast(p);
		return;
	}
	t38_v21_sig = 1;
	for (k = 0; k < p->nfields; k++) {
		const struct t38_field *fl = &p->field[k];
		switch (fl->type) {
		case T38_HDLC_DATA:
			if (t38_rlen + fl->len <= HDLC_MAX - 2) {
				flip_octets(t38_rframe + t38_rlen, fl->data,
					    fl->len);
				t38_rlen += fl->len;
			} else {
				t38_rover = 1;
			}
			break;
		case T38_HDLC_FCS_OK:
		case T38_HDLC_FCS_BAD:
		case T38_HDLC_FCS_OK_SIG_END:
		case T38_HDLC_FCS_BAD_SIG_END:
			if (t38_rx_v21 && t38_rlen >= 2 && !t38_rover) {
				/* with its FCS, as the DTE has frames */
				s16 good = !t38_rlost &&
					(fl->type == T38_HDLC_FCS_OK ||
					 fl->type == T38_HDLC_FCS_OK_SIG_END);
				u16 crc = hdlc_fcs(t38_rframe, t38_rlen) ^
					0xffff;
				if (!good)
					crc ^= 0x5a5a;
				t38_rframe[t38_rlen] = crc & 0xff;
				t38_rframe[t38_rlen + 1] = crc >> 8;
				queue_frame(t38_rframe, t38_rlen + 2, good);
			}
			t38_rlen = t38_rover = t38_rlost = 0;
			if (fl->type == T38_HDLC_FCS_OK_SIG_END ||
			    fl->type == T38_HDLC_FCS_BAD_SIG_END)
				t38_v21_end();
			break;
		case T38_HDLC_SIG_END:
			t38_v21_end();
			break;
		default:
			break;
		}
	}
}


/*
 *    commands
 */

/* transmit mod (the receiver stops); get_bit gives the bits */
void Fax::start_tx(enum fax_mod mod, s16 short_train, fax_get_bit_t get_bit)
{
	stop_rx();
	tx_mod = mod;
	tx_short = short_train;
	eod = 0;
	dle = 0;
	if (t38) {
		t38_tx_start(mod == FM_V21 ? TK_V21 : TK_FAST, mod,
			     !short_train);
		return;
	}
	tx.init(mod, short_train, srate, get_bit, this);
	tx_on = 1;
}

/* receive mod, the bits to put_bit; a V.17 short train starts from the
   last long one.  -1 when out of memory.  T.38: the packets bring the
   bits */
s16 Fax::start_rx(enum fax_mod mod, s16 short_train, fax_put_bit_t put_bit)
{
	stop_rx();
	rx_mod = mod;
	rx_trained = 0;
	if (t38) {
		if (mod == FM_V21)
			t38_rx_v21 = 1;
		return 0;
	}
	if (rx.init(mod, short_train, srate, put_bit, this,
			&rx_mem))
		return -1;
	rx_on = 1;
	return 0;
}

/* to state s, counting its samples from 0 */
void Fax::set_state(enum c1_state s)
{
	DSP_DBG("fax: state %d -> %d\n", state, s);
	state = s;
	count = 0;
	dte_idle = 0;
	if (s != C1_FRM)
		tcf_bits = 0;           /* (no TCF made here) */
}

/* +FTH waits for the DTE's next frame: none being built, none to go,
   no end asked for (and on T.38 none going out: the final frame's time
   is not the DTE's) */
bool Fax::fth_waiting() const
{
	return !hlen && !hready && !dle && !fth_closing() &&
		!(t38 && t38_hpos >= 0);
}

/* the DTE sent nothing for DTE_WAIT_MS samples in +FTH or +FTM: the
   carrier off, the data dropped, ERROR (T.31 8.3.3, 8.3.5 c)) */
void Fax::dte_timeout()
{
	DSP_DBG("fax: no data from the DTE for %d ms: ERROR\n",
		DTE_WAIT_MS);
	stop_tx();
	head = tail = nbits = 0;
	hlen = hready = 0;
	set_state(C1_IDLE);
	report_status(FAX_STATUS_FRAME_ERROR);
}

/* +FTH=3: HDLC on V.21 channel 2, CONNECT at once for the first
   frame */
void Fax::begin_fth()
{
	stop_tx();
	set_state(C1_FTH);
	hlen = hready = 0;
	/* 1 s of flags first */
	V21Tx::hdlc_tx_start(300, 16);
	start_tx(FM_V21, 0, V21Tx::hdlc_tx_cb);
	report_status(FAX_STATUS_CONNECT);
}

/* +FRH=3: HDLC from V.21 channel 2; CONNECT once flags come with a
   carrier */
void Fax::begin_frh()
{
	stop_tx();
	set_state(C1_FRH);
	frh_connected = 0;
	v21_noflag = 0;
	listen_v21();
}

/* V.21 channel 2's HDLC received, its frames queued for +FRH: a
   running V.21 receiver kept (frames may already be queued) */
void Fax::listen_v21()
{
	if (t38) {
		rx_mod = FM_V21;
		t38_rx_v21 = 1;
	} else if (!rx_on || rx_mod != FM_V21) {
		start_rx(FM_V21, 0, V21Rx::hdlc_rx_cb);
		V21Rx::hdlc_rx_reset();
		rflags = 0;
		flag_run = 0;
	}
}

/* +FTM: data at mod, CONNECT at once */
void Fax::begin_ftm(enum fax_mod mod, s16 short_train)
{
	stop_tx();
	set_state(C1_FTM);
	head = tail = nbits = 0;
	ftm_data = 0;
	start_tx(mod, short_train, ftm_get_bit);
	report_status(FAX_STATUS_CONNECT);
}

/* +FRM: data at mod, CONNECT once trained (T.38: its first data); -1
   when out of memory */
s16 Fax::begin_frm(enum fax_mod mod, s16 short_train)
{
	stop_tx();
	set_state(C1_FRM);
	rbyte = rbitn = 0;
	if (frm_listen(mod, short_train))
		return -1;
	/* T.38 with local TCF (method 1, T.38 clause 8): the +FRM after a
	   DCS is its TCF, which no packet brings: made here, as a gateway
	   makes it for its fax machine */
	if (t38 && t38_local_tcf && t38_dcs_in) {
		DSP_DBG("fax: local TCF to the DTE\n");
		tcf_wait = ms2samples(mod_train_ms(mod, 1), srate);
		tcf_bits = fax_mod_bps(mod) * 3 / 2;
		tcf_acc = 0;
	}
	t38_dcs_in = 0;
	return 0;
}

/* +FRM's receivers: mod's, and V.21 channel 2's for its flags until the
   training (T.31 8.3.4: a different signal).  T.38: V.21's frames taken
   too, for the +FRH that follows a +FCERROR.  -1 when out of memory */
s16 Fax::frm_listen(enum fax_mod mod, s16 short_train)
{
	if (start_rx(mod, short_train, frm_put_bit))
		return -1;
	if (t38) {
		t38_rx_v21 = 1;
		return 0;
	}
	if (vrx.init(FM_V21, 0, srate, V21Rx::hdlc_rx_cb, this, nullptr))
		return 0;               /* (V.21's takes no memory) */
	vrx_on = 1;
	V21Rx::hdlc_rx_reset();
	rflags = 0;
	flag_run = 0;
	return 0;
}

/* V.21's preamble while +FRM waits for its carrier (T.31 8.3.4): the
   fast receiver off, V.21's kept (its frames for the +FRH=3 that
   follows).  +FAR=0: +FCERROR.  +FAR=1: +FRH:3, then an implied
   +FRH=3 (8.5.1, 8.4.2), its CONNECT with the flags */
void Fax::frm_v21()
{
	DSP_DBG("fax: V.21 flags in +FRM%s\n", far_on ? ": +FRH:3" : "");
	if (t38) {
		stop_rx();
		t38_rx_v21 = 1;
	} else {
		/* (untrained: nothing of it to keep for a short train) */
		rx.release();
		std::swap(rx, vrx);
		vrx_on = 0;
		rx_on = 1;
	}
	rx_mod = FM_V21;
	rx_trained = 0;
	if (far_on) {
		static const char t[] = "\r\n+FRH:3\r\n";
		modem_send_to_tty(modem, t, static_cast<int>(sizeof(t) - 1));
		set_state(C1_FRH);
		frh_connected = 0;
		v21_noflag = 0;
		return;
	}
	set_state(C1_IDLE);
	report_status(FAX_STATUS_FCERROR);
}

/* +FRM or +FRH found a signal that is not the one asked for (T.31
   8.4.1): back to command state with +FCERROR.  +FRM's receivers stop;
   +FRH's V.21 receiver goes on (as in command state) */
void Fax::other_signal()
{
	DSP_DBG("fax: a different signal in state %d: +FCERROR\n", state);
	if (state == C1_FRM)
		stop_rx();
	set_state(C1_IDLE);
	report_status(FAX_STATUS_FCERROR);
}

/* T.38: a carrier came (mod, its enum fax_mod; FM_NONE for one that
   class 1 has no code for), from its indicator or its data: for +FRH
   before its CONNECT a different signal unless V.21; for +FRM before
   its CONNECT unless mod.  Tones (CED, CNG) and V.8 are not carriers
   here (mod < 0) */
void Fax::t38_signal(s16 mod)
{
	if (mod < 0)
		return;
	if (state == C1_FRH && !frh_connected && mod != FM_V21)
		other_signal();
	else if (state == C1_FRM && !rx_trained && mod != rx_mod) {
		if (mod == FM_V21)
			frm_v21();
		else
			other_signal();
	}
}

/* a class 1 command (FAX_CMD_*); param: the T.31 <mod>, or the time in
   10 ms for +FTS / +FRS.  1 when it started (the result codes come from
   FAX_process), -1 for ERROR */
int FAX_class1_command(void *obj, unsigned cmd, unsigned param)
{
	Fax *f = static_cast<Fax*>(obj);
	enum fax_mod mod;
	s16 short_train;

	if (!f)
		return -1;
	DSP_DBG("fax: command %u, %u\n", cmd, param);
	switch (cmd) {
	case FAX_CMD_FTS:
		f->stop_tx();
		f->set_state(C1_FTS);
		f->duration = static_cast<s32>(param) * f->srate / 100;
		return 1;
	case FAX_CMD_FRS:
		f->stop_tx();
		f->set_state(C1_FRS);
		f->duration = static_cast<s32>(param) * f->srate / 100;
		f->rx_quiet = 0;
		/* the remote's frames heard meanwhile, for the +FRH that
		   follows: after our TCF the DTE waits for silence
		   (+FRS=1, efax) while the receiver's CFR may already be
		   coming, and the wait lasts until it is over */
		f->listen_v21();
		return 1;
	case FAX_CMD_FTH:
		if (param != 3)
			return -1;
		f->begin_fth();
		return 1;
	case FAX_CMD_FRH:
		if (param != 3)
			return -1;
		f->begin_frh();
		return 1;
	case FAX_CMD_FTM:
		if (!fax_mod_from_code(param, &mod, &short_train) || mod == FM_V21)
			return -1;
		f->begin_ftm(mod, short_train);
		return 1;
	case FAX_CMD_FRM:
		if (!fax_mod_from_code(param, &mod, &short_train) || mod == FM_V21)
			return -1;
		return f->begin_frm(mod, short_train) ? -1 : 1;
	case FAX_CMD_FAR:
		if (param > 1)
			return -1;
		f->far_on = static_cast<s16>(param);
		return 0;
	default:
		DSP_DBG("fax: bad command: %x\n", cmd);
		return -1;
	}
}


/*
 *    T.38 from the core
 */

/* (dsplibs.h) the line becomes T.38: the transmission in progress over
   again on it (the frame or data not yet out), the receiver on its
   packets */
int FAX_t38_start(void *obj, void (*tx)(void *ctx, const void *ifp),
		  void *ctx, int max_data, int local_tcf)
{
	Fax *f = static_cast<Fax*>(obj);
	s16 was_tx;

	if (!f)
		return -1;
	DSP_DBG("fax: T.38 from now on, state %d%s\n", f->state,
		local_tcf ? ", local TCF" : "");
	f->t38_tx = tx;
	f->t38_ctx = ctx;
	f->t38_max = max_data > 0 ? max_data : T38_DATA_MAX;
	f->t38_local_tcf = local_tcf != 0;
	if (f->t38)
		return 0;
	was_tx = f->tx_on;
	f->tx_on = 0;
	if (f->rx_on) {
		f->rx.release();
		f->rx_on = 0;
	}
	f->stop_vrx();
	if (f->state == C1_FRM && f->rx_trained) {
		/* the data that was coming in is cut off */
		f->out_end();
		f->set_state(C1_IDLE);
		f->report_status(FAX_STATUS_NOCARRIER);
	}
	f->t38 = 1;
	f->t38_last_ind = -1;
	f->t38_kind = TK_NONE;
	f->t38_sig = f->t38_v21_sig = 0;
	f->t38_rlen = f->t38_rover = 0;
	f->rx_trained = 0;
	switch (f->state) {
	case C1_CED:
		if (f->count >= ms2samples(ANS_SILENCE_MS, f->srate))
			f->t38_ind(T38_IND_CED);
		else
			f->t38_ind(T38_IND_NO_SIGNAL);
		break;
	case C1_FTH:
		f->t38_tx_start(TK_V21, FM_V21, 0);
		break;
	case C1_FTM:
		if (was_tx)
			f->t38_tx_start(TK_FAST, f->tx_mod, !f->tx_short);
		break;
	case C1_FRH:
		f->t38_rx_v21 = 1;
		break;
	case C1_FRM:
		f->t38_rx_v21 = 1;
		f->t38_ind(T38_IND_NO_SIGNAL);
		break;
	default:
		f->t38_ind(T38_IND_NO_SIGNAL);
		break;
	}
	return 0;
}

/* (dsplibs.h) back to the audio: a transmission ends (OK), a receiver
   starts again on it */
void FAX_t38_stop(void *obj)
{
	Fax *f = static_cast<Fax*>(obj);

	if (!f || !f->t38)
		return;
	DSP_DBG("fax: T.38 over, state %d\n", f->state);
	f->t38 = 0;
	f->t38_kind = TK_NONE;
	f->t38_rx_v21 = 0;
	f->t38_mute = 0;
	f->tcf_bits = 0;
	switch (f->state) {
	case C1_FTH:
	case C1_FTM:
		f->set_state(C1_IDLE);
		f->report_status(FAX_STATUS_OK);
		break;
	case C1_FRH:
		f->start_rx(FM_V21, 0, Fax::V21Rx::hdlc_rx_cb);
		break;
	case C1_FRM:
		f->frm_listen(f->rx_mod, 0);
		break;
	default:
		break;
	}
}

/* (dsplibs.h) a packet that came */
void FAX_t38_rx(void *obj, const void *ifp)
{
	Fax *f = static_cast<Fax*>(obj);

	if (f && f->t38)
		f->t38_rx(static_cast<const struct t38_ifp *>(ifp));
}

/* (dsplibs.h) a packet that did not come: the frames that it was in go
   to the DTE with a bad FCS (the engine makes the FCS of a frame that
   came over T.38, so a gap in it would have a good one) */
void FAX_t38_lost(void *obj)
{
	Fax *f = static_cast<Fax*>(obj);

	if (f && f->t38) {
		f->t38_rlost = 1;
		f->t38_elost = 1;
	}
}


/*
 *    class 1.0: V.34 half-duplex (T.31's V.34 data mode)
 */

/* (V34HdxHost) */
static s16 v34_get_bit_cb(void *ctx, s16 primary)
{
	return static_cast<Fax *>(ctx)->v34_get_bit(primary);
}

/* (V34HdxHost) */
static void v34_put_bit_cb(void *ctx, s16 primary, s16 bit)
{
	static_cast<Fax *>(ctx)->v34_put_bit(primary, bit);
}

/* (V34HdxHost) */
static void v34_event_cb(void *ctx, s16 ev)
{
	static_cast<Fax *>(ctx)->v34_event(ev);
}

/* the V.34 modem on the line: V.8 first (no CNG: CM), calling V.21 as
   well, for an answerer without V.8 */
void Fax::v34_start()
{
	V21Tx::hdlc_tx_start(0, 0);     /* (the control channel's) */
	cc_idle = 1;
	cng_n = -1;
	set_state(C1_V8);
	if (caller)
		listen_v21();
}

/* the V.34 modem gone (V.8 found none at the other end, or the DTE's
   <DLE><EOT>, or the line went) */
void Fax::v34_drop()
{
	v34_hdx_free(hdx);
	hdx = nullptr;
	v34_on = 0;
}

/* <DLE> and c to the DTE */
void Fax::v34_out_code(u8 c)
{
	if (nout >= RX_OUT)
		out_flush();
	out[nout++] = DLE;
	out[nout++] = static_cast<char>(c);
}

/* a frame (with its FCS) to the DTE, <DLE><ETX> after it */
void Fax::v34_out_frame(const u8 *d, s16 len)
{
	for (s16 k = 0; k < len; k++)
		out_byte(d[k]);
	v34_out_code(ETX);
	DSP_DBG("fax: V.34 frame of %d octets to the DTE\n", len);
}

/* the modem's next bit: the primary channel's frames (-1 after the
   last, once the DTE's <DLE><ctrl> came), the control channel's (flags
   between them) */
s16 Fax::v34_get_bit(s16 primary)
{
	if (primary) {
		s16 b = EcmTx::hdlc_tx_bit();
		return b == FAX_BIT_END ? -1 : b;
	}
	return V21Tx::hdlc_tx_bit();
}

/* a bit from the modem into the HDLC receiver of its channel */
void Fax::v34_put_bit(s16 primary, s16 bit)
{
	if (primary)
		EcmRx::hdlc_rx_bit(bit);
	else
		V21Rx::hdlc_rx_bit(bit);
}

/* the modem's ev (enum v34hdx_event): the control channel up (the first
   time +F34: and CONNECT), the primary channel up; each told to the DTE
   in its data */
void Fax::v34_event(s16 ev)
{
	switch (ev) {
	case V34HDX_CC_UP:
		if (!v34_on) {
			char t[32];
			s32 r = v34_hdx_rate(hdx);
			v34_on = 1;
			snprintf(t, sizeof(t), "\r\n+F34:%d,1\r\n",
				 static_cast<int>(r / 2400));
			modem_send_to_tty(modem, t,
					  static_cast<int>(strlen(t)));
			set_state(C1_V34);
			report_status(FAX_STATUS_CONNECT);
			DSP_DBG("fax: V.34 half-duplex, %" PRId32 " bit/s\n", r);
		}
		V21Rx::hdlc_rx_reset();
		v34_out_code(V34_CTRL);
		v34_out_code(V34_CRATE + 1);
		break;
	case V34HDX_PRIMARY_UP:
		EcmRx::hdlc_rx_reset();
		v34_out_code(V34_PRI);
		v34_out_code(static_cast<u8>(V34_PRATE +
					     v34_hdx_rate(hdx) / 2400));
		break;
	default:
		break;
	}
}

/* the next primary channel frame from the DTE; none yet (flags), or -1
   once it said <DLE><ctrl> and they are out */
s16 Fax::hdlc_tx_next(HdlcEcm, u8 *frame, s16 /* max */)
{
	if (pri_tail == pri_head)
		return pri_end ? -1 : 0;
	s16 n = priq[pri_tail].len;
	memcpy(frame, priq[pri_tail].data, n);
	pri_tail = (pri_tail + 1) % ECM_QUEUE;
	return n;
}

/* the DTE's data in V.34's data mode: its frames (each to <DLE><ETX>,
   no FCS) for the control channel, or after <DLE><pri> the primary one,
   until <DLE><ctrl>; <DLE><EOT> ends the call */
void Fax::v34_read_dte()
{
	char ch;

	for (;;) {
		s16 *head = dte_pri ? &pri_head : &cc_head;
		s16 tail = dte_pri ? pri_tail : cc_tail;
		s16 size = dte_pri ? ECM_QUEUE : FRAME_QUEUE;
		u8 c;

		if ((*head + 1) % size == tail || v34_eot)
			return;
		if (modem_recv_from_tty(modem, &ch, 1) != 1)
			return;
		c = static_cast<u8>(ch);
		if (!vdle && c == DLE) {
			vdle = 1;
			continue;
		}
		if (!vdle) {
			if (vframe.len < ECM_MAX - 2)
				vframe.data[vframe.len++] = c;
			continue;
		}
		vdle = 0;
		switch (c) {
		case DLE:
			if (vframe.len < ECM_MAX - 2)
				vframe.data[vframe.len++] = DLE;
			break;
		case SUB:
			for (s16 k = 0; k < 2; k++)
				if (vframe.len < ECM_MAX - 2)
					vframe.data[vframe.len++] = DLE;
			break;
		case ETX:
			if (vframe.len) {
				struct v34_frame *q = dte_pri ? priq : ccq;
				q[*head] = vframe;
				*head = static_cast<s16>((*head + 1) % size);
			}
			vframe.len = 0;
			break;
		case V34_PRI:
			if (!dte_pri && v34_hdx_source(hdx)) {
				dte_pri = 1;
				pri_req = 1;
				pri_end = 0;
				pri_head = pri_tail = 0;
				EcmTx::hdlc_tx_start(8 * 8, 3 * 8);
			}
			vframe.len = 0;
			break;
		case V34_CTRL:
			if (dte_pri) {
				dte_pri = 0;
				pri_end = 1;
			}
			vframe.len = 0;
			break;
		case EOT:
			DSP_DBG("fax: <DLE><EOT> from the DTE\n");
			v34_eot = 1;
			return;
		default:
			break;  /* (a rate renegotiation and the like) */
		}
	}
}

/* class 1.0's samples: the V.34 modem's line, the DTE's data; while V.8
   goes on (calling) V.21 too: the answerer's flags drop the modem, and
   +FRH's CONNECT and frames follow as in class 1 */
void Fax::v34_process(const s16 *in, s16 *out, s32 n)
{
	if (state == C1_V34)
		v34_read_dte();
	if (v34_eot) {
		v34_drop();
		v34_eot = 0;
		set_state(C1_IDLE);
		report_status(FAX_STATUS_OK);
		std::fill(out, out + n, 0);
		return;
	}
	/* <DLE><pri>: the primary channel once our frames are out */
	if (pri_req && cc_head == cc_tail && cc_idle) {
		pri_req = 0;
		v34_hdx_primary(hdx);
	}
	s16 r = v34_hdx_process(hdx, const_cast<s16 *>(in), out, n);
	if (r != DPSTAT_OK && r != DPSTAT_CONNECT) {
		if (v34_on) {
			/* the line went: <DLE><EOT> */
			DSP_DBG("fax: V.34 failed\n");
			v34_out_code(EOT);
			v34_drop();
			set_state(C1_IDLE);
			report_status(FAX_STATUS_NOCARRIER);
			return;
		}
		/* none at the other end: class 1 (calling, +FRH's frames;
		   answering, the ANSam was the CED: +FTH's) */
		DSP_DBG("fax: no V.34 half-duplex: class 1\n");
		v34_drop();
		if (caller) {
			set_state(C1_FRH);
			frh_connected = 0;
			listen_v21();
		} else {
			begin_fth();
		}
		return;
	}
	count += n;
	if (!v34_on && state == C1_V8 && caller && rx_on) {
		for (s32 i = 0; i < n; i++)
			rx.sample(in[i]);
		if (rflags >= 2 && rx.carrier) {
			DSP_DBG("fax: V.21 flags: no V.8, class 1\n");
			v34_drop();
			set_state(C1_FRH);
			frh_connected = 0;
		}
	}
}

/*
 *    object
 */

/* class 1 on modem m at srate samples/s once the call is up: the caller
   receives the DIS, the answerer sends CED first.  NULL when out of
   memory */
void *FAX_create(struct modem *m, unsigned caller, u32 srate)
{
	Fax *f = new (std::nothrow) Fax();
	if (!f)
		return nullptr;
	f->modem = m;
	f->srate = srate;
	f->caller = caller;
	f->t38_last_ind = -1;
	f->cng_n = -1;
	DSP_DBG("fax: create, %s\n", caller ? "caller" : "answerer");
	if (caller) {
		f->begin_frh();           /* the called fax sends DIS */
		/* its CNG (tests: DSP_FAX_CNG=0, none) */
		if (env_on("DSP_FAX_CNG"))
			f->cng_n = 0;
	} else {
		f->set_state(C1_CED);
		f->state = C1_CED;
	}
	return f;
}

/* (dsplibs.h) an answerer whose answer tone has been on the line for
   ms already (adaptive answer: the data answer's ANSam, before the call
   was found to be a fax call): CED for what is left of its 3 s (none
   past them), then its gap and the frames */
void FAX_answer_tone(void *obj, u32 ms)
{
	Fax *f = static_cast<Fax*>(obj);

	if (!f || f->caller || f->state != C1_CED)
		return;
	if (ms > FAX_CED_MS)
		ms = FAX_CED_MS;
	f->count = ms2samples(ANS_SILENCE_MS + ms, f->srate);
	DSP_DBG("fax: %" PRIu32 " ms of answer tone sent already\n", ms);
}

/* (dsplibs.h) class 1.0: the V.34 modem has the line first */
int FAX_v34(void *obj, unsigned maxp, unsigned minp, unsigned /* prefc */)
{
	Fax *f = static_cast<Fax*>(obj);
	V34HdxHost h = { f, v34_get_bit_cb, v34_put_bit_cb, v34_event_cb };

	if (!f || f->hdx || f->t38 || !maxp)
		return -1;
	f->hdx = v34_hdx_create(f->modem, static_cast<s16>(f->caller), 1,
				f->srate, &h);
	if (!f->hdx)
		return -1;
	v34_hdx_rates(f->hdx, static_cast<s16>(maxp), static_cast<s16>(minp));
	f->v34_start();
	DSP_DBG("fax: class 1.0, V.34 half-duplex up to %u\n", maxp * 2400);
	return 0;
}

/* free what FAX_create made */
void FAX_delete(void *obj)
{
	Fax *f = static_cast<Fax*>(obj);
	if (!f)
		return;
	DSP_DBG("fax: delete\n");
	if (f->hdx)
		f->v34_drop();
	f->stop_rx();
	delete f;
}

/* count samples of 16 bit audio in and out: the transmitter, the
   receiver and the state of the command, the data to and from the DTE.
   On T.38 the samples are its time, the audio silence.  The next result
   (FAX_STATUS_*), or 0 */
int FAX_process(void *obj, void *in, void *out, int count)
{
	Fax *f = static_cast<Fax*>(obj);
	s16 *src = static_cast<s16*>(in), *dst = static_cast<s16*>(out);
	s32 i;
	s16 status = 0;

	if (f->hdx) {
		/* class 1.0's V.34 */
		f->v34_process(src, dst, count);
		if (!f->hdx && f->state == C1_FTH) {
			/* (dropped, answering: ours from now on) */
			std::fill(dst, dst + count, 0);
		}
		goto results;
	}
	if (f->state == C1_FTH || f->state == C1_FTM)
		f->read_dte();

	for (i = 0; i < count; i++) {
		f32 y = 0, x = f->t38 ? 0 : src[i];

		f->in_power += 0.002f * (x * x - f->in_power);
		if (f->t38) {
			if (f->t38_kind != TK_NONE)
				f->t38_tx_sample();
		} else if (f->state == C1_CED)
			y = fax_ced_sample(f->count, f->srate);
		else if (f->cng_n >= 0) {
			if (f->cng_n % ms2samples(3500, f->srate) <
			    ms2samples(500, f->srate))
				y = FAX_CED_RMS * 1.41421f *
				    sinf(2 * static_cast<f32>(M_PI) * 1100 *
					 static_cast<f32>(f->cng_n %
							    f->srate) /
					 f->srate);
			f->cng_n++;
		} else if (f->tx_on) {
			y = f->tx.sample();
			if (f->tx.done) {
				f->tx_on = 0;
				if (f->state == C1_FTH || f->state == C1_FTM) {
					f->set_state(C1_IDLE);
					f->report_status(FAX_STATUS_OK);
				}
			}
		}
		dst[i] = dsp_clip16(y);

		if (f->rx_on && !f->tx_on)
			f->rx.sample(x);
		if (f->vrx_on && !f->tx_on)
			f->vrx.sample(x);
		f->count++;

		/* the answerer's flags, or the first +FRH over: no more
		   CNG */
		if (f->cng_n >= 0 && (f->state != C1_FRH || f->rflags))
			f->cng_n = -1;

		switch (f->state) {
		case C1_CED:
			if (f->t38) {
				if (f->count == 1)
					f->t38_ind(T38_IND_NO_SIGNAL);
				else if (f->count ==
					 ms2samples(ANS_SILENCE_MS, f->srate))
					f->t38_ind(T38_IND_CED);
			}
			if (f->count >= ms2samples(FAX_CED_END_MS, f->srate))
				f->begin_fth();
			break;
		case C1_FTH:
		case C1_FTM:
			if (f->state == C1_FTH ? !f->fth_waiting() :
			    f->head != f->tail || f->eod)
				f->dte_idle = 0;
			else if (++f->dte_idle >=
				 ms2samples(DTE_WAIT_MS, f->srate))
				f->dte_timeout();
			break;
		case C1_FTS:
			if (f->count >= f->duration) {
				f->set_state(C1_IDLE);
				f->report_status(FAX_STATUS_OK);
			}
			break;
		case C1_FRS:
			if (f->t38 ? !f->t38_sig :
			    f->in_power < tone_power(150))
				f->rx_quiet++;
			else
				f->rx_quiet = 0;
			if (f->rx_quiet >= f->duration) {
				f->set_state(C1_IDLE);
				f->report_status(FAX_STATUS_OK);
			}
			break;
		case C1_FRH:
			if (f->nstatus)
				break;  /* the CONNECT goes out first */
			if (f->ftail != f->fhead) {
				struct rx_frame *fr = &f->frames[f->ftail];
				s16 k;
				if (!f->frh_connected) {
					f->frh_connected = 1;
					f->report_status(FAX_STATUS_CONNECT);
					break;  /* data after the CONNECT */
				}
				for (k = 0; k < fr->len; k++)
					f->out_byte(fr->data[k]);
				f->out_end();
				f->t38_dcs_in = f->t38 && fr->ok &&
					fr->len >= 3 &&
					(fr->data[2] & 0xfe) == 0x82;
				f->ftail = (f->ftail + 1) % FRAME_QUEUE;
				f->set_state(C1_IDLE);
				f->report_status(fr->ok ? FAX_STATUS_OK : FAX_STATUS_FRAME_ERROR);
			} else if (!f->frh_connected &&
				   (f->t38 ? f->t38_v21_sig :
				    f->flag_run >= 1 && f->rx.carrier)) {
				f->frh_connected = 1;
				f->report_status(FAX_STATUS_CONNECT);
			} else if (!f->frh_connected && !f->t38) {
				/* V.21's carrier with no preamble: a fast
				   modulation, its chance flags alone */
				if (!f->rx.carrier)
					f->v21_noflag = 0;
				else if (++f->v21_noflag >=
					 ms2samples(FRH_OTHER_MS, f->srate))
					f->other_signal();
			} else if (f->frh_connected &&
				   (f->t38 ? !f->t38_v21_sig :
				    f->rx.carrier_run <
				    -ms2samples(200, f->srate))) {
				/* the carrier went away before a frame */
				f->out_end();
				f->set_state(C1_IDLE);
				f->report_status(FAX_STATUS_NOCARRIER);
			}
			break;
		case C1_FRM:
			if (f->t38) {
				if (f->tcf_bits)
					f->t38_tcf_sample();
				break;  /* (else t38_rx_fast) */
			}
			if (!f->rx_trained && f->vrx_on &&
			    f->flag_run >= FRM_V21_FLAGS && f->vrx.carrier) {
				f->frm_v21();
			} else if (!f->rx_trained && f->rx.trained) {
				f->rx_trained = 1;
				f->stop_vrx();
				f->report_status(FAX_STATUS_CONNECT);
			} else if (f->rx_trained && !f->rx.carrier) {
				f->out_end();
				f->stop_rx();
				f->set_state(C1_IDLE);
				f->report_status(FAX_STATUS_NOCARRIER);
			}
			break;
		default:
			break;
		}
	}
	if (f->t38)
		f->t38_flush();

results:
	/* data received after a CONNECT follows it on the tty */
	if (!f->nstatus || f->status[0] != FAX_STATUS_CONNECT)
		f->out_flush();

	/* the DTE stops FRH, FRM and FRS with any character but XON and
	   XOFF, before their CONNECT too (T.31 8.3.2, 8.3.4, 8.3.6) */
	if (f->state == C1_FRM || f->state == C1_FRH || f->state == C1_FRS) {
		char c;
		while (modem_recv_from_tty(f->modem, &c, 1) == 1) {
			if (c == 0x11 || c == 0x13)
				continue;
			DSP_DBG("fax: receive aborted by the DTE\n");
			if (f->state == C1_FRM)
				f->stop_rx();
			f->set_state(C1_IDLE);
			f->report_status(FAX_STATUS_OK);
			break;
		}
	}

	if (f->nstatus) {
		status = f->status[0];
		std::copy(f->status + 1, f->status + f->nstatus, f->status);
		f->nstatus--;
		DSP_DBG("fax: status %d\n", status);
	}
	return status;
}
