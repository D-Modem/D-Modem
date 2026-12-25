/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t30.cpp - a group 3 fax machine (ITU-T T.30, with or without error
 *            correction mode) on the fax modulations of fax_modems.cpp
 *
 *    Control messages go as HDLC frames on V.21 channel 2, pages and the
 *    training check on V.27ter, V.29 or V.17.  The calling machine sends:
 *
 *        caller                          answerer
 *        CNG ...                         CED
 *                                        [CSI] DIS
 *        [TSI] DCS, TCF
 *                                        CFR (or FTT: a lower rate)
 *        page
 *        MPS / EOP / EOM
 *                                        MCF (RTP, RTN: retrain)
 *        ...
 *        DCN
 *
 *    In error correction mode (T.30 Annex A, T.4 Annex A) the page goes in
 *    blocks of up to 256 HDLC frames (FCD) on the fast modulation, each
 *    block followed by RCP and then PPS on V.21: MCF if all frames came,
 *    else PPR with a map of those to send again.
 *
 *    With T.38 (t30_config.t38) the same machine runs on IFP packets
 *    instead of the modulations, as a T.38 terminal: each transmission
 *    is a no-signal indicator and 75 ms, the modulation's indicator and
 *    its training's time (V.21: a second of flags), then its data, paced
 *    as the modulation would carry it (HDLC frames whole, without FCS;
 *    T.4 data and the TCF's zeros), the last with its end, a tail, and
 *    no-signal; what comes in is taken the same way, a sig-end or
 *    no-signal for the end of the carrier.
 *
 */

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dm_types.h"
#include "dsp.h"
#include "env.h"
#include "bits.h"
#include "fax.h"
#include "fax_hdlc.h"
#include "jbig.h"
#include "jpeg.h"
#include "t43.h"
#include "t44.h"
#include "t434.h"
#include "t30.h"

namespace dsp {

/* frame control fields as they come off the line (T.30 5.3.6); the
   lowest bit is set in frames of the machine that received the DIS
   (DTC and CIG have it set: they are DIS and CSI but for that bit) */
enum {
	FCF_DIS = 0x80, FCF_CSI = 0x40, FCF_NSF = 0x20, FCF_DTC = 0x81,
	FCF_CIG = 0x41, FCF_NSC = 0x21,
	/* (the bits in the order they go, the first one the highest; the
	   lowest the X bit, where it has one) */
	FCF_SUB = 0xc2, FCF_SID = 0xa2,         /* with the DCS */
	FCF_PWD = 0xc1, FCF_SEP = 0xa1,         /* with the DTC (no X bit) */
	FCF_DCS = 0x82, FCF_TSI = 0x42, FCF_NSS = 0x22,
	FCF_CFR = 0x84, FCF_FTT = 0x44,
	FCF_EOM = 0x8e, FCF_MPS = 0x4e, FCF_EOP = 0x2e,
	FCF_PRI_EOM = 0x9e, FCF_PRI_MPS = 0x5e, FCF_PRI_EOP = 0x3e,
	FCF_MCF = 0x8c, FCF_RTP = 0xcc, FCF_RTN = 0x4c,
	FCF_PIP = 0xac, FCF_PIN = 0x2c,
	FCF_DCN = 0xfa, FCF_CRP = 0x1a,
	/* error correction mode */
	FCF_PPS = 0xbe, FCF_PPR = 0xbc, FCF_RR = 0x6e, FCF_RNR = 0xec,
	FCF_FDM = 0xfc,         /* a file's diagnostic (T.30 Annex B) */
	FCF_CTC = 0x12, FCF_CTR = 0xc4, FCF_EOR = 0xce, FCF_ERR = 0x1c,
	FCF_NULL = 0x00,
	/* on the fast modulation (T.4 Annex A) */
	FCF_FCD = 0x06, FCF_RCP = 0x86,
};

#define HDLC_ADDR       0xff
#define HDLC_CTRL       0x03
#define HDLC_FINAL      0x10

#define MAX_FRAMES      6       /* NSS, TSI, SUB, SID and DCS */
#define FRAME_MAX       96      /* our frames (an NSF of T30_NSF_MAX);
				   received ones may be longer */
#define RX_FRAME_MAX    260

/* the timers (T.30 5.4.3) */
#define T1_MS           35000   /* to find the other machine */
#define T2_MS           6000    /* for a command */
#define T4_MS           3000    /* for a response */
/* T.30 5.3.1: the preamble (1 s) and at most 3 s +15% of frames after
   it: a message that the timer finds still coming gets that time */
#define MSG_MAX_MS      (1000 + 3450)
#define MSG_STEP_MS     100     /* the timer again while it comes */
#define RESPONSE_GAP_MS 75      /* between a message and the answer */
#define TRIES           3
#define HOST_MS         30000   /* for the host (t30_config's host) */
#define T3_MS           8000    /* to alert the operator (5.4.3.3: 5 to
				   15 s; within the sender's three tries) */

/* error correction mode */
#define ECM_FRAMES      256     /* in a block at most */
#define T85_MAX_ROWS    32768   /* in a T.85 page at most */
#define T43_MAX_ROWS    4800    /* ... T.43 (A3 is 3307 at 200 dpi) */
#define T43_MAX_COLOURS 4096    /* in a T.43 palette (12 bits) */
#define T43_MAX_GREYS   16      /* ... grey levels for T.43 grey */
#define ECM_SIZE        256     /* octets in our frames */
#define ECM_RX_MAX      (ECM_SIZE + 8)  /* a received frame and its FCS */
#define ECM_PPRS        4       /* PPRs for a block before CTC */
#define T5_MS           60000   /* RNR: the receiver busy for so long at
				   most (5.4.3.1) */
/* the fast modulations, best first, with their DCS rate bits (11-14 as
   bit 0-3); for T.38 their data and training indicator (V.17: the short
   training, the long one is the next) and the training's time */
static const struct rate {
	enum fax_mod mod;
	s32 bps;
	u16 bits;
	s16 family;                     /* 2: V.17, 1: V.29, 0: V.27ter */
	s16 t38_data, t38_ind;
	s16 train_ms, long_train_ms;
} rates[] = {
	{ FM_V17_14400, 14400, 0x8, 2, T38_DATA_V17_14400,
	  T38_IND_V17_14400_SHORT, 142, 1393 },
	{ FM_V17_12000, 12000, 0xa, 2, T38_DATA_V17_12000,
	  T38_IND_V17_12000_SHORT, 142, 1393 },
	{ FM_V17_9600,  9600,  0x9, 2, T38_DATA_V17_9600,
	  T38_IND_V17_9600_SHORT, 142, 1393 },
	{ FM_V17_7200,  7200,  0xb, 2, T38_DATA_V17_7200,
	  T38_IND_V17_7200_SHORT, 142, 1393 },
	{ FM_V29_9600,  9600,  0x1, 1, T38_DATA_V29_9600,
	  T38_IND_V29_9600, 234, 234 },
	{ FM_V29_7200,  7200,  0x3, 1, T38_DATA_V29_7200,
	  T38_IND_V29_7200, 234, 234 },
	{ FM_V27_4800,  4800,  0x2, 0, T38_DATA_V27_4800,
	  T38_IND_V27_4800, 708, 708 },
	{ FM_V27_2400,  2400,  0x0, 0, T38_DATA_V27_2400,
	  T38_IND_V27_2400, 943, 943 },
};
#define NRATES ((s16)std::size(rates))

/* The states, each with its name for the log: X(id, name).  S_IDLE,
   then the answering (receiving) side's, then the calling (sending)
   side's, then those of both. */
#define T30_STATES(X) \
	X(S_IDLE, "idle") \
	/* answering (receiving) */ \
	X(S_CED, "CED") \
	X(S_WAIT_DCS, "wait DCS")          /* after our DIS */ \
	X(S_RX_TCF, "receive TCF") \
	X(S_RX_PAGE, "receive page")       /* after CFR or MCF */ \
	X(S_WAIT_POST, "wait post-page command") \
	X(S_WAIT_DCN, "wait DCN") \
	X(S_RX_ECM, "receive ECM block")   /* a block of ECM frames */ \
	X(S_WAIT_PPS, "wait PPS")          /* the command after the block */ \
	/* calling (sending) */ \
	X(S_CNG, "CNG")                    /* waiting for the DIS */ \
	X(S_TCF, "send TCF") \
	X(S_WAIT_CFR, "wait CFR") \
	X(S_PAGE, "send page") \
	X(S_WAIT_MCF, "wait MCF") \
	X(S_ECM_TX, "send ECM block") \
	X(S_WAIT_PPS_RESP, "wait PPS response") /* MCF, PPR, RNR to our PPS */ \
	X(S_WAIT_CTR, "wait CTR") \
	X(S_HOST, "wait for the host")     /* t30_resume() */ \
	X(S_PRI, "interrupt")              /* the procedure interrupt */ \
	/* both */ \
	X(S_GAP, "gap")                    /* silence before the next one */ \
	X(S_TX_FRAMES, "send frames") \
	X(S_DONE, "done")

enum state {
#define T30_STATE_ID(id, name) id,
	T30_STATES(T30_STATE_ID)
#undef T30_STATE_ID
};
/* the number of states (not an enumerator: a switch need not name it) */
#define T30_STATE_ONE(id, name) + 1
const s32 S_COUNT = 0 T30_STATES(T30_STATE_ONE);
#undef T30_STATE_ONE

/* T.38: what is going out, and its steps */
enum t38_tx {
	T38_TX_NONE, T38_TX_V21, T38_TX_TCF, T38_TX_PAGE, T38_TX_ECM,
};
enum t38_step {
	T38_STEP_SILENCE,               /* no-signal, 75 ms */
	T38_STEP_TRAIN,                 /* the indicator, the training */
	T38_STEP_DATA,
	T38_STEP_TAIL,                  /* after the end, then no-signal */
};
#define T38_CHUNK_MAX   300             /* data octets in a packet */
#define T38_V21_MAX     7               /* V.21 ones (T.38 7.5) */

static const char *const state_name[] = {
#define T30_STATE_NAME(id, name) name,
	T30_STATES(T30_STATE_NAME)
#undef T30_STATE_NAME
};
static_assert(std::size(state_name) == S_COUNT, "a name for each state");

struct frame {
	unsigned char data[FRAME_MAX];
	s16 len;                        /* without the FCS */
};

/* HDLC: frames on V.21, ECM frames (FCD, RCP) on the fast modulation */
struct T30 : HdlcTx<T30, FRAME_MAX, HdlcV21>,
	     HdlcTx<T30, 4 + ECM_SIZE, HdlcEcm>,
	     HdlcRx<T30, RX_FRAME_MAX, HdlcV21>,
	     HdlcRx<T30, ECM_RX_MAX, HdlcEcm> {
	typedef HdlcTx<T30, FRAME_MAX, HdlcV21> V21Tx;
	typedef HdlcTx<T30, 4 + ECM_SIZE, HdlcEcm> EcmTx;
	typedef HdlcRx<T30, RX_FRAME_MAX, HdlcV21> V21Rx;
	typedef HdlcRx<T30, ECM_RX_MAX, HdlcEcm> EcmRx;

	struct t30_config cfg;
	s32 srate;
	enum state state, after_tx;     /* where to go when the frames went */
	enum t30_result result;
	s32 count;                      /* samples in this state */
	s32 timer;                      /* samples left, 0: none */
	s32 t1;                         /* samples to T1, 0: off */
	s16 tries;

	/* the transmitter: frames, a modem or a tone */
	s16 tx_on;
	FaxTx tx;
	struct frame frames[MAX_FRAMES];
	s16 nframes, cur_frame;         /* the next one to send */
	s32 gap;                        /* S_GAP: samples left */
	void (T30::*after_gap)();
	s32 tcf_bits;                   /* to send */
	T4Bits page_bits;
	size_t page_pos;

	/* receivers: V.21 for frames, a fast one for TCF and pages */
	FaxRx v21;
	FaxRx fast;
	s16 fast_on;
	FaxRxMemory mem;
	unsigned char msg[MAX_FRAMES * 2][RX_FRAME_MAX];
	s16 msg_len[MAX_FRAMES * 2], nmsg;
	s16 msg_ready;

	/* the session */
	s16 remote_dis_ok;
	unsigned char dis[16];          /* the remote's DIS FIF */
	s16 dis_len;
	s16 rate;                       /* index in rates[] */
	s16 fine, mr, min_ms;
	s16 width;                      /* the pages' (DCS bits 17, 18) */
	s16 length;                     /* ... their length (bits 19, 20):
					   0 A4, 1 B4, 2 unlimited */
	s16 duplex;                     /* ... double-sided (bits 113,
					   114): 0, 1 alternate, 2
					   continuous */
	s16 unc;                        /* the uncompressed mode (T.4 Table 5:
					   DIS and DCS bit 26) */
	char remote_ident[21];
	char remote_sub[21], remote_sep[21], remote_pwd[21];
	unsigned char remote_nsf[T30_NSF_MAX], remote_nss[T30_NSF_MAX],
		remote_nsc[T30_NSF_MAX];
	s16 remote_nsf_len, remote_nss_len, remote_nsc_len;
	unsigned char nsf_buf[T30_NSF_MAX];     /* cfg.nsf's copy */

	/* sending */
	T4Page page, next;
	s16 have_page, have_next;
	s16 page_tries;
	s16 last_post;                  /* MPS, EOM, EOP */
	/* procedure interrupts: the host asked for one (t30_interrupt());
	   our post-page command was a PRI-Q, or (receiving) our response
	   PIP or PIN; agreed (t30_status' interrupt); receiving, the
	   PRI-Q that waits for the host */
	s16 pri_req, pri_sent, interrupt, pri_fcf;
	s16 pri_pin;                    /* the host asked for PIN */
	enum state pri_next;            /* ECM: the state after our answer
					   to the PPS-PRI-Q that waits */
	s16 cng;                        /* S_CNG with the tone */
	s16 need_retrain;
	/* the X bit of our frames: we called (received the DIS) */
	s16 x_bit;
	/* host: what it waits for (S_HOST), what follows; the remote's
	   DIS's best, and whether it has a document to be polled */
	s16 waiting;
	s16 remote_poll;
	void (T30::*after_host)();
	s32 remote_bps;
	s16 remote_fine, remote_ecm;
	s16 src_width;                  /* the page's width before page_settings() */
	s16 host_width = T4_WIDTH;      /* t30_session()'s */

	/* receiving */
	T4Page rx_page;
	T4Rx t4rx;
	s16 rx_page_on;
	s16 page_ok;
	s16 eop_acked;                  /* MCF to an EOP sent: all came */
	s32 zero_run, max_zero_run, tcf_trained;

	s16 pages;

	/* error correction mode */
	s16 ecm_on;                     /* this call has it */
	s16 ecm_size;                   /* octets in a frame: 256 or 64 */
	s16 ecm_page, ecm_block;        /* the counters of PPS (the pages of
					   the call, the blocks of the page) */
	s16 ecm_long_train;             /* after CTC */
	s16 jpeg;                       /* the pages in T.42 JPEG: 1 grey,
					   2 colour (with ECM only) */
	s16 t85;                        /* the pages in T.85 (JBIG), not MH
					   or MR (with ECM only) */
	s16 mmr;                        /* the pages in MMR (T.6), with ECM
					   only */
	s16 t43;                        /* in T.43 (lossless JBIG): 1 grey,
					   2 colour (with ECM only) */
	s16 mrc;                        /* in T.44 (MRC): 1 grey, 2 colour,
					   3 black and white (MRCbw) */
	s16 mrc_mode;                   /* ... its T.44 mode (1 to 4) */
	s16 mrc_ycc;                    /* ... its image layers in YCC
					   (bit 119) */
	s16 jpeg_bits;                  /* the JPEG's bits a component (8,
					   12) */
	s16 jpeg_ycc;                   /* ... in sYCC (Annex K), not
					   CIELAB */
	s16 bft;                        /* the page is a binary file
					   (T.434), with ECM only */
	s16 files, files_left_out;      /* (t30_status') */
	std::vector<unsigned char> bft_rx;      /* files' octets so far */
	T44Shared mrc_shared;           /* T.44 mode 4: the global shared
					   data of the document received */
	/* page_mrc()'s look for text on the page, the last one's (the
	   page's samples where they are, the mode) */
	mutable const unsigned char *worth_pix;
	mutable size_t worth_len;
	mutable u32 worth_sum;          /* (samples of it: another page in
					   the same place) */
	mutable s16 worth_mode, worth;
	/* sending */
	std::vector<unsigned char> ecm_doc;     /* the page's coded data */
	size_t ecm_doc_pos;             /* where the block starts */
	s16 ecm_frames;                 /* in the block */
	s16 ecm_last;                   /* the block ends the page */
	unsigned char ecm_send[32];     /* frames to (re)send */
	s16 ppr_count, rnr_count;
	s16 ecm_eor;                    /* EOR sent for the block: ERR to
					   come, not MCF */
	s16 ecm_lost;                   /* a block given up (EOR): the
					   document not whole */
	s64 clock;              /* samples since the start */
	s64 t5_start;           /* the first RNR (T5) */
	bool rnr_test;          /* test: our ECM receiver answers RNR
				   always ($DSP_T30_RNR) */
	bool ppr_test;          /* test: ... PPR always, frame 0 never
				   kept ($DSP_T30_PPR) */
	s16 etx_frame, etx_rcp;         /* the next frame to look at, RCPs */
	/* receiving */
	std::vector<unsigned char> ecm_rx;      /* the block's frames */
	std::vector<unsigned char> doc_rx;      /* T.85, T.42: the page so
						   far */
	s16 ecm_rx_len[ECM_FRAMES]; /* -1: not (yet) received */
	s16 ecm_rx_frames;              /* in the block, -1: not known */
	s16 ecm_rx_redo;                /* the block's frames asked for
					   again as they did not decode */
	s16 ecm_rcp;
	/* non-ECM: our last post-page response, to the command post_fcf,
	   and the state it took us to (a repeated command gets it again) */
	s16 post_fcf, post_resp;
	enum state post_state;
	s16 page_heard;                 /* S_RX_PAGE: a training was found */
	s16 lose_fcf, tx_mute;          /* test: DSP_T30_LOSE */
	s32 lose_n;
	s16 last_resp;                  /* our last response, for RR */
	unsigned char last_resp_fif[32];
	s16 last_resp_len;
	enum state last_resp_next;

	/* T.38: the transmission going out as packets */
	s16 t38_kind;                   /* enum t38_tx */
	s16 t38_step;                   /* enum t38_step */
	s32 t38_wait;                   /* samples left in the step, -1:
					   it starts */
	s32 t38_acc;                    /* the data's time: bits x srate */
	s16 t38_due;                    /* octets the line had time for */
	s16 t38_debt;                   /* octets of time to go first (the
					   frame's FCS and a flag) */
	s16 t38_last_ind;               /* the indicator sent last */
	s16 t38_long_train;             /* V.17: the long training */
	unsigned char t38_frame[4 + ECM_SIZE], t38_next[4 + ECM_SIZE];
	s16 t38_frame_len, t38_frame_pos, t38_next_len; /* -1: none */
	size_t t38_t4_pos, t38_t4_len;  /* T.4 octets sent, in all */
	/* receiving */
	unsigned char t38_hdlc[RX_FRAME_MAX];
	s16 t38_hdlc_len;                 /* the V.21 frame so far */
	unsigned char t38_ecm[ECM_RX_MAX];
	s16 t38_ecm_len;                /* the ECM frame so far */
	/* a packet lost in the V.21 frame, or the ECM frame, so far: its
	   FCS_OK does not make it good (T.38 sends no FCS to check) */
	s16 t38_hdlc_lost, t38_ecm_lost;
	s16 t38_heard;                  /* the fast modulation came */

	/* V.34 half-duplex (T.30 Annex F): the modem from the start, until
	   V.8 has no V.34 for it (it goes then) */
	void *hdx;
	s16 v34_on;                     /* its control channel has been up */
	s16 cc_tx;                      /* our frames on the control channel */
	s16 cc_flag;                    /* the idle flag's next bit */
	s16 pri_end;                    /* the ECM block's primary channel
					   ended (its get_bit() said -1) */

	void set_state(enum state s);
	void start_timer(s32 ms);
	void stop_fast();
	void start_fast(s16 short_train);
	void restart_v21();
	void add_frame(s16 fcf, const unsigned char *fif, s16 len);
	void send_frames(enum state next_);
	void new_frames();
	void gap_then(s32 ms, void (T30::*f)());
	void finish(enum t30_result r);
	void send_dcn(enum t30_result r);
	void send_dis();
	void send_dtc();
	void send_dis_dtc(s16 dtc);
	void add_nsf(s16 fcf);
	void keep_nsf(unsigned char *buf, s16 *n, const unsigned char *d,
		      s16 len);
	void got_dis();
	void start_page_rx();
	void page_done();
	void line_time_check();
	void tcf_done();
	void got_dcs(const unsigned char *fif, s16 len);
	void dcs_coding(const unsigned char *fif, s16 len);
	const char *coding_name() const;
	void rx_message();
	void encode_page();
	void send_tcf();
	void send_dcs();
	void send_page();
	s16 load_next();
	void send_post_page();
	void post_respond(s16 fcf, s16 pri);
	void pri_response();
	void suspend();
	s16 choose();
	s16 fallback_rate() const;
	/* one of the modems in mask is permitted (cfg.modems; 0: all) */
	s16 modem_ok(u16 mask) const
	{
		return !cfg.modems || (cfg.modems & mask);
	}
	void next_page_or_end();
	void page_settings();
	s16 fit_width(s16 w) const;
	s16 remote_width_of() const;
	void sender_message();
	void host_wait(enum t30_wait w, void (T30::*f)());
	void host_dcs();
	s16 host_page(void (T30::*f)());
	void host_event(s16 ev, s16 arg);
	s16 hdlc_tx_next(HdlcV21, unsigned char *buf, s16 max);
	void hdlc_rx_frame(HdlcV21, const unsigned char *d, s16 len,
			   bool whole);
	void on_timeout();
	void tx_done();
	/* error correction mode */
	s16 post_command();
	void start_ecm_page();
	void start_ecm_block();
	void send_ecm_burst();
	s16 block_command() const;
	void send_pps();
	void send_ctc();
	void send_eor();
	void send_rr();
	s16 hdlc_tx_next(HdlcEcm, unsigned char *buf, s16 max);
	void start_ecm_rx();
	void ecm_block_end();
	void hdlc_rx_frame(HdlcEcm, const unsigned char *d, s16 len,
			   bool whole);
	void ecm_frame_in(const unsigned char *d, s16 len);
	bool ecm_block_decodes(bool last, unsigned char *map);
	void jbig_page();
	void mmr_page();
	void jpeg_page();
	void t43_page();
	void mrc_page();
	bool bft_page();
	s16 page_jpeg(const T4Page &p) const;
	s16 page_t43(const T4Page &p) const;
	s16 page_mrc(const T4Page &p) const;
	s16 dis_mrc_mode() const;
	s16 dis_mrcbw_mode() const;
	s16 mrc_max() const;
	s16 page_bft(const T4Page &p) const;
	bool left_out(const T4Page &p);
	void got_pps(const unsigned char *fif, s16 len);
	void ecm_respond(s16 fcf, const unsigned char *fif, s16 len,
			 enum state next_);
	enum state ecm_page_end(s16 fcf2, bool pri = false);
	void ecm_post_respond(s16 fcf2, enum state next_, bool pri);
	void ecm_pri_response();
	f32 tone(f32 freq);
	f32 tx_sample();
	void rx_sample(f32 x);
	void take_message();
	/* T.38 */
	void t38_start(s16 kind);
	void t38_ind(s16 ind);
	void t38_data(s16 type, const unsigned char *d, s16 n, s16 end);
	s16 t38_get_frame(unsigned char *buf);
	void t38_flush();
	void t38_tx_sample();
	void t38_sample();
	void t38_rx(const struct t38_ifp *p);
	void t38_frame_in(const unsigned char *d, s16 len);
	void t38_t4_in(const unsigned char *d, s32 n);
	void t38_signal_end();
	/* V.34 half-duplex */
	void hdx_drop();
	s16 hdx_get_bit(s16 primary);
	void hdx_put_bit(s16 primary, s16 bit);
	void hdx_event(s16 ev);
};


/*
 *    bits of the facsimile information field
 */

/* set a bit, numbered from 1 as in T.30 Table 2 */
static void set_bit(unsigned char *fif, s16 bit)
{
	fif[(bit - 1) / 8] |= 1 << ((bit - 1) % 8);
}

/* the FIF made octets long (at least): the extend bits (24, 32, ...) of
   the octets before the last set */
static void fif_extend(unsigned char *fif, s16 *len, s16 octets)
{
	for (s16 o = 3; o < octets; o++)
		set_bit(fif, 8 * o);
	if (*len < octets)
		*len = octets;
}

/* fcf is PRI-MPS, PRI-EOM or PRI-EOP */
static bool is_pri(s16 fcf)
{
	return fcf == FCF_PRI_MPS || fcf == FCF_PRI_EOM || fcf == FCF_PRI_EOP;
}

/* the PRI-Q of MPS, EOM or EOP */
static s16 pri_of(s16 fcf)
{
	return fcf == FCF_MPS ? FCF_PRI_MPS : fcf == FCF_EOM ? FCF_PRI_EOM :
		FCF_PRI_EOP;
}

/* a bit of a FIF of len octets; 0 beyond its end */
static s16 get_bit(const unsigned char *fif, s16 len, s16 bit)
{
	if ((bit - 1) / 8 >= len)
		return 0;
	return (fif[(bit - 1) / 8] >> ((bit - 1) % 8)) & 1;
}

/* the extension bits up to the octet of T.85's bits 78 and 79 */
static void t85_octets(unsigned char *fif)
{
	for (s16 bit = 32; bit <= 72; bit += 8)
		set_bit(fif, bit);
}

/* a DCS's T.85: bit 78, or bit 79 (another L0) alone as spandsp sends
   it */
static s16 dcs_t85(const unsigned char *fif, s16 len)
{
	return get_bit(fif, len, 78) || get_bit(fif, len, 79);
}

/* a FIF of len octets in the debug output, as hex (what: its name) */
static void fif_log(const char *what, const unsigned char *fif, s16 len)
{
	char hex[3 * 16 + 1];
	s16 n = 0;
	for (s16 k = 0; k < len && k < 16; k++)
		n = static_cast<s16>(n + snprintf(hex + n, sizeof(hex) - n,
						  " %02x", fif[k]));
	hex[n] = 0;
	DSP_DBG("t30: %s fif%s\n", what, hex);
}

/* the page width a DCS gives (bits 17 and 18: 0 0 A4, 1 0 B4, 0 1 A3;
   1 1 is invalid: A4) */
static s16 dcs_width(const unsigned char *fif, s16 len)
{
	s16 b17 = get_bit(fif, len, 17), b18 = get_bit(fif, len, 18);
	return b17 && !b18 ? T4_WIDTH_B4 : !b17 && b18 ? T4_WIDTH_A3 : T4_WIDTH;
}

/* the recording length a DCS gives (bits 19 and 20: 0 0 A4, 1 0 B4,
   0 1 unlimited; 1 1 is invalid: A4): 0 A4, 1 B4, 2 unlimited */
static s16 dcs_length(const unsigned char *fif, s16 len)
{
	s16 b19 = get_bit(fif, len, 19), b20 = get_bit(fif, len, 20);
	return b20 && !b19 ? 2 : b19 && !b20 ? 1 : 0;
}

/* double-sided pages as a DCS gives them (bits 113 and 114): 0 no, 1
   alternate, 2 continuous mode */
static s16 dcs_duplex(const unsigned char *fif, s16 len)
{
	return get_bit(fif, len, 114) ? 2 : get_bit(fif, len, 113) ? 1 : 0;
}

/* the minimum scan line time a DIS asks for (bits 21-23), ms */
static s16 dis_min_ms(const unsigned char *fif, s16 len)
{
	static const s16 ms[8] = { 20, 40, 10, 10, 5, 40, 20, 0 };
	s16 c = get_bit(fif, len, 21) << 2 | get_bit(fif, len, 22) << 1 |
		get_bit(fif, len, 23);
	return ms[c];
}

/* ... and its code in a DCS */
static void dcs_min_ms(unsigned char *fif, s16 ms)
{
	switch (ms) {
	case 40: set_bit(fif, 23); break;
	case 10: set_bit(fif, 22); break;
	case 5:  set_bit(fif, 21); break;
	case 0:  set_bit(fif, 21); set_bit(fif, 22); set_bit(fif, 23); break;
	default: break;                 /* 20 ms */
	}
}

/* the rates a DIS offers */
static s16 dis_rate_ok(const unsigned char *fif, s16 len, const struct rate *r)
{
	u16 v = get_bit(fif, len, 11) | get_bit(fif, len, 12) << 1 |
		     get_bit(fif, len, 13) << 2 | get_bit(fif, len, 14) << 3;
	switch (r->family) {
	case 2:
		return v == 0xb || v == 0xf || (v & 0x8);
	case 1:
		return v & 0x1;
	default:
		return r->bps == 2400 || (v & 0x2);
	}
}

/* the modem mask bit of a rate's family (V.27ter, V.29, V.17) */
static u16 family_modem(s16 family)
{
	return family == 2 ? T30_MODEM_V17 :
	       family == 1 ? T30_MODEM_V29 : T30_MODEM_V27;
}

/* a CSI / TSI: 20 characters, the last first */
static s16 put_ident(unsigned char *d, const char *id)
{
	s16 k;
	s32 n = id ? static_cast<s32>(strlen(id)) : 0;
	if (n > 20)
		n = 20;
	for (k = 0; k < 20; k++)
		d[k] = k < n ? static_cast<unsigned char>(id[n - 1 - k]) : ' ';
	return 20;
}

/* a received CSI / TSI into id (21 octets): in reading order, the
   spaces around it and anything not printable out */
static void get_ident(char *id, const unsigned char *d, s16 len)
{
	s16 k, n = 0;
	if (len > 20)
		len = 20;
	for (k = len - 1; k >= 0; k--)
		id[n++] = d[k] >= 32 && d[k] < 127 ? d[k] : ' ';
	while (n && id[n - 1] == ' ')
		n--;
	id[n] = 0;
	for (k = 0; id[k] == ' '; k++)
		;
	memmove(id, id + k, n - k + 1);
}


/*
 *    the transmitter
 */

/* to state s: its samples counted from 0, the timer off */
void T30::set_state(enum state s)
{
	DSP_DBG("t30: %s -> %s\n", state_name[state], state_name[s]);
	state = s;
	count = 0;
	timer = 0;
}

/* on_timeout() in ms */
void T30::start_timer(s32 ms)
{
	timer = ms2samples(ms, srate);
}

static void page_bit(void *ctx, s16 bit);

/* the fast receiver off, its V.17 equalizer kept in mem */
void T30::stop_fast()
{
	if (fast_on && !cfg.t38) {
		fast.save(&mem);
		fast.release();
	}
	fast_on = 0;
}

/* the fast receiver on at the call's rate (short_train: V.17 short
   training, from what mem keeps); stays off when out of memory (T.38:
   none, its data comes in packets) */
void T30::start_fast(s16 short_train)
{
	stop_fast();
	t38_heard = 0;
	t38_ecm_len = 0;
	t38_ecm_lost = 0;
	if (v34_on)
		return;         /* (the primary channel's bits instead) */
	if (cfg.t38)
		fast_on = 1;
	else if (!fast.init(rates[rate].mod, short_train, srate,
			      page_bit, this, &mem))
		fast_on = 1;
}


/* a frame for the next message: address, control, fcf with our X bit
   and len octets of fif (cut to what FRAME_MAX leaves) */
void T30::add_frame(s16 fcf, const unsigned char *fif, s16 len)
{
	struct frame *f;
	if (nframes == MAX_FRAMES)
		return;
	f = &frames[nframes++];
	f->data[0] = HDLC_ADDR;
	f->data[1] = HDLC_CTRL;
	/* the lowest bit says who sent it (the one that got the DIS) */
	f->data[2] = static_cast<unsigned char>(fcf | x_bit);
	if (len > FRAME_MAX - 3)
		len = FRAME_MAX - 3;
	if (len)
		memcpy(f->data + 3, fif, len);
	f->len = 3 + len;
}

/* the configured non-standard frame (cfg.nsf) as fcf: NSF, NSC or
   NSS (none if it is empty) */
void T30::add_nsf(s16 fcf)
{
	if (cfg.nsf && cfg.nsf_len > 0)
		add_frame(fcf, cfg.nsf, cfg.nsf_len > T30_NSF_MAX ?
			  T30_NSF_MAX : cfg.nsf_len);
}

/* a received non-standard frame's FIF (len octets at d) into buf and
   *n, T30_NSF_MAX octets at most */
void T30::keep_nsf(unsigned char *buf, s16 *n, const unsigned char *d,
		   s16 len)
{
	if (len > T30_NSF_MAX)
		len = T30_NSF_MAX;
	memcpy(buf, d, static_cast<size_t>(len));
	*n = len;
}

/* the HDLC transmitter's next V.21 frame (FCS and flags are its); -1
   after the last */
s16 T30::hdlc_tx_next(HdlcV21, unsigned char *buf, s16 /* max */)
{
	struct frame *f;
	if (cur_frame >= nframes)
		return -1;
	f = &frames[cur_frame++];
	memcpy(buf, f->data, f->len);
	return f->len;
}

/* send the frames added; then on to state next */
void T30::send_frames(enum state next_)
{
	if (nframes)
		frames[nframes - 1].data[1] |= HDLC_FINAL;
	cur_frame = 0;
	if (v34_on) {
		/* on the control channel (the modem's bits): a few flags
		   first, three after the last frame */
		V21Tx::hdlc_tx_start(4 * 8, 3 * 8);
		cc_tx = 1;
		after_tx = next_;
		set_state(S_TX_FRAMES);
		DSP_DBG("t30: send %d frames, fcf %02x (control channel)\n",
			nframes, frames[nframes - 1].data[2]);
		return;
	}
	if (cfg.t38) {
		t38_start(T38_TX_V21);
	} else {
		/* a second of flags first (T.30 5.3.1), three after the
		   last frame */
		V21Tx::hdlc_tx_start(300 / 8 * 8, 3 * 8);
		tx.init(FM_V21, 0, srate, V21Tx::hdlc_tx_cb, this);
	}
	tx_on = 1;
	after_tx = next_;
	set_state(S_TX_FRAMES);
	DSP_DBG("t30: send %d frames, fcf %02x\n", nframes,
		frames[nframes - 1].data[2]);
	/* test: the nth message of the frame type DSP_T30_LOSE names goes
	   out as silence (lost on the line), its timing kept */
	if (lose_fcf && (frames[nframes - 1].data[2] & 0xfe) == lose_fcf &&
	    --lose_n == 0) {
		DSP_DBG("t30: (test) this one lost\n");
		tx_mute = 1;
		lose_fcf = 0;
	}
}

/* an empty message to add frames to */
void T30::new_frames()
{
	nframes = 0;
}

/* silence, then f */
void T30::gap_then(s32 ms, void (T30::*f)())
{
	set_state(S_GAP);
	gap = ms2samples(ms, srate);
	after_gap = f;
}

/* the end of the call, with result r unless one was set before */
void T30::finish(enum t30_result r)
{
	if (result == T30_RUNNING) {
		result = r;
		DSP_DBG("t30: finished: %s\n", t30_result_text(r));
	}
	stop_fast();
	set_state(S_DONE);
}

/* a DCN, then the end */
void T30::send_dcn(enum t30_result r)
{
	if (result == T30_RUNNING)
		result = r;
	new_frames();
	add_frame(FCF_DCN, nullptr, 0);
	send_frames(S_DONE);
}


/*
 *    receiving: the answering machine
 */

/* CSI and DIS: we receive, on V.27ter, V.29 and V.17 as far as max_bps
   goes, fine, MR, any length, 0 ms scan time, ECM if configured (and
   have a document to be polled, if the host says so) */
void T30::send_dis()
{
	send_dis_dtc(0);
}

/* polling: CIG and DTC, what we receive as the DIS has it, and we are
   the receiver from now on */
void T30::send_dtc()
{
	cfg.sending = 0;
	if (cfg.ecm && ecm_rx.empty())
		ecm_rx.assign(static_cast<size_t>(ECM_FRAMES) * ECM_SIZE, 0);
	send_dis_dtc(1);
}

/* the DIS (dtc 0) or DTC */
void T30::send_dis_dtc(s16 dtc)
{
	unsigned char fif[16] = { 0 }, id[20];
	s16 len = 3;

	if (!dtc && cfg.polled)
		set_bit(fif, 9);                /* a document to be polled */
	if (v34_on)
		set_bit(fif, 6);                /* V.8 capabilities */
	set_bit(fif, 10);                       /* receives */
	/* V.27ter, V.29 and V.17 as far as the configuration goes (its
	   rates and its modems).  T.30 has no code for V.17 without V.29
	   and V.27ter, or for V.29 alone at 7200 bit/s and less: a DCS on
	   a modem not permitted gets FTT (tcf_done()) */
	if (modem_ok(T30_MODEM_V17) && cfg.max_bps > 9600) {
		set_bit(fif, 11), set_bit(fif, 12), set_bit(fif, 14);
	} else if (modem_ok(T30_MODEM_V29) && cfg.max_bps >= 7200) {
		set_bit(fif, 11);
		if (modem_ok(T30_MODEM_V27))
			set_bit(fif, 12);
	} else {
		set_bit(fif, 12);
	}
	set_bit(fif, 15);                       /* fine */
	set_bit(fif, 16);                       /* MR */
	if (cfg.wide == 2)
		set_bit(fif, 17);               /* A4 and B4 (1 0) */
	else if (cfg.wide)
		set_bit(fif, 18);               /* A4, B4 and A3 (bits 17 and
						   18: 0 1) */
	/* the length (bits 19 and 20): unlimited (0 1), or as
	   cfg.rec_length says: A4 (0 0), A4 and B4 (1 0) */
	if (cfg.rec_length == 2)
		set_bit(fif, 19);
	else if (cfg.rec_length != 1)
		set_bit(fif, 20);
	set_bit(fif, 21), set_bit(fif, 22), set_bit(fif, 23);   /* 0 ms */
	set_bit(fif, 24);                       /* a fourth octet */
	set_bit(fif, 26);                       /* the uncompressed mode */
	len = 4;
	if (cfg.ecm) {
		set_bit(fif, 27);               /* error correction mode */
		set_bit(fif, 31);               /* T.6 (MMR), with ECM */
		len = 4;
		if (!cfg.no_t85 || !cfg.no_colour || !cfg.no_mrc || cfg.bft) {
			t85_octets(fif);
			len = 10;
		}
		if (cfg.bft)
			set_bit(fif, 53);       /* binary files (T.434) */
		if (!cfg.no_colour) {
			set_bit(fif, 68);       /* JPEG (T.42) */
			set_bit(fif, 69);       /* in full colour */
			set_bit(fif, 71);       /* 12 bits a component */
			set_bit(fif, 73);       /* without subsampling */
			set_bit(fif, 74);       /* other illuminants */
			set_bit(fif, 75);       /* other gamuts */
			if (!cfg.no_t43) {
				set_bit(fif, 36);       /* T.43 */
				set_bit(fif, 37);       /* plane interleave too */
			}
		}
		if (!cfg.no_mrc) {
			/* T.44 up to mode 4 (or mrc_max; bits 92-94: 0, 0,
			   1; Note 50: bit 94 the MSB), stripes as long as
			   the page (bit 95), MRCbw (bit 115: black and
			   white pages, T.4 H.5.5, also without colour),
			   T.45 (bit 116, with colour), the SharedDataMemory
			   level 1 (bits 117-118: 0, 1: 1 Mbyte, which keeps
			   the senders' dictionaries small), and T.89
			   profiles 2 and 3 of JBIG2 (bits 124-126: 1, 0,
			   0) */
			s16 m = mrc_max();
			set_bit(fif, 80);
			set_bit(fif, 88);
			if (m & 1)
				set_bit(fif, 92);
			if (m & 2)
				set_bit(fif, 93);
			if (m & 4)
				set_bit(fif, 94);
			set_bit(fif, 95);
			set_bit(fif, 96);
			set_bit(fif, 104);
			set_bit(fif, 112);
			set_bit(fif, 115);
			len = 15;
			if (m >= 4) {
				if (!cfg.no_colour)
					set_bit(fif, 116);
				set_bit(fif, 118);
				set_bit(fif, 120);
				set_bit(fif, 124);
				len = 16;
			}
		}
		if (!cfg.no_t85) {
			set_bit(fif, 78);       /* T.85 */
			set_bit(fif, 79);       /* any L0 */
		}
		if (!cfg.no_colour) {
			/* sYCC JPEG (Annex K); T.44 with its image
			   layers in YCC too (bit 119) */
			fif_extend(fif, &len, 16);
			set_bit(fif, 127);
			if (!cfg.no_mrc)
				set_bit(fif, 119);
		}
	}
	/* double-sided pages (bits 113 and 114; Note 68: 114 with 113) */
	if (cfg.duplex && (!cfg.sending || dtc)) {
		fif_extend(fif, &len, 15);
		set_bit(fif, 113);
		if (cfg.duplex == 2)
			set_bit(fif, 114);
	}
	/* the subaddress, selective polling and password frames we take
	   (bits 49, 47 and 50, in the seventh octet) */
	if (cfg.take_sub || cfg.take_sep || cfg.take_pwd) {
		if (len < 7) {
			set_bit(fif, 24), set_bit(fif, 32);
			set_bit(fif, 40), set_bit(fif, 48);
			len = 7;
		}
		if (cfg.take_sep)
			set_bit(fif, 47);
		if (cfg.take_sub)
			set_bit(fif, 49);
		if (cfg.take_pwd)
			set_bit(fif, 50);
	}
	fif_log(dtc ? "DTC" : "DIS", fif, len);
	new_frames();
	add_nsf(dtc ? FCF_NSC : FCF_NSF);
	if (dtc) {
		add_frame(FCF_CIG, id, put_ident(id, cfg.poll_ident ?
						 cfg.poll_ident : cfg.ident));
		/* selective polling and its password, if the polled one
		   takes them */
		if (cfg.sep && *cfg.sep && get_bit(dis, dis_len, 47))
			add_frame(FCF_SEP, id, put_ident(id, cfg.sep));
		if (cfg.pwd && *cfg.pwd && get_bit(dis, dis_len, 50))
			add_frame(FCF_PWD, id, put_ident(id, cfg.pwd));
	} else
		add_frame(FCF_CSI, id, put_ident(id, cfg.ident));
	add_frame(dtc ? FCF_DTC : FCF_DIS, fif, len);
	send_frames(S_WAIT_DCS);
}

/* after our CFR or MCF: a new page coming (ECM: its first block) */
void T30::start_page_rx()
{
	s16 v17 = rates[rate].family == 2;
	if (rx_page_on) {
		t4rx.release();
		rx_page.release();
	}
	rx_page.init(width, fine);
	t4rx.init(&rx_page, mr);
	rx_page_on = 1;
	doc_rx.clear();
	if (ecm_on) {
		/* the blocks of the page; the frames' buffer also when the
		   session became the receiver after it started (polling, or
		   a procedure interrupt and t30_restart()) */
		if (ecm_rx.empty())
			ecm_rx.assign(static_cast<size_t>(ECM_FRAMES) * ECM_SIZE, 0);
		ecm_block = 0;
		ecm_rx_frames = -1;
		ecm_rx_redo = 0;
		for (s16 k = 0; k < ECM_FRAMES; k++)
			ecm_rx_len[k] = -1;
		start_ecm_rx();
		return;
	}
	start_fast(v17);
	page_heard = 0;
	set_state(S_RX_PAGE);
	start_timer(T2_MS * 2);
}

/* fast receiver callback: the bits of the TCF (the longest run of
   zeros), of a page, or of an ECM block */
static void page_bit(void *ctx, s16 bit)
{
	T30 *t = static_cast<T30*>(ctx);
	if (t->state == S_RX_TCF) {
		if (bit) {
			t->zero_run = 0;
		} else if (++t->zero_run > t->max_zero_run) {
			t->max_zero_run = t->zero_run;
		}
		t->tcf_trained = 1;
	} else if (t->state == S_RX_PAGE && t->rx_page_on) {
		t->t4rx.bit(bit);
	} else if (t->state == S_RX_ECM) {
		t->EcmRx::hdlc_rx_bit(bit);
	}
}

/* a total coded scan line longer than T.4 3.2 permits (13 s: data, fill
   and EOL, or fill alone): the receiver disconnects */
void T30::line_time_check()
{
	if (!t4rx.line_too_long(rates[rate].bps))
		return;
	DSP_DBG("t30: a scan line of more than 13 s: disconnect\n");
	t4rx.release();
	rx_page.release();
	rx_page_on = 0;
	stop_fast();
	send_dcn(T30_ERR_PAGE);
}

/* the response to the page: MCF if it came, RTN if not */
void T30::page_done()
{
	T4Page *p = &rx_page;
	t4rx.end();
	page_ok = p->rows > 100 && p->bad_rows * 20 < p->rows;
	DSP_DBG("t30: page of %" PRId32 " rows, %" PRId32 " bad: %s\n",
		p->rows, p->bad_rows, page_ok ? "ok" : "bad");
	if (page_ok) {
		pages++;
		if (cfg.page_received)
			cfg.page_received(cfg.ctx, p);
	}
	t4rx.release();
	p->release();
	rx_page_on = 0;
	stop_fast();
	set_state(S_WAIT_POST);
	start_timer(T2_MS);
}

/* the end of the TCF: CFR if half of it (750 ms) came as zeros in a
   row, else FTT; on T.38 with local TCF (none came) CFR.  FTT also
   when the DCS chose a modem that the configuration does not permit
   (the DIS can not always tell: V.17 is only offered with V.29 and
   V.27ter), so that the sender steps down */
void T30::tcf_done()
{
	s32 bps = rates[rate].bps;
	s16 local = cfg.t38 && cfg.t38_local_tcf;
	s16 ok = local || max_zero_run >= bps * 3 / 4;        /* 750 ms */
	if (!modem_ok(family_modem(rates[rate].family))) {
		DSP_DBG("t30: DCS on a modem not permitted (%" PRId32
			" bit/s): FTT\n", bps);
		ok = 0;
	}
	if (local)
		DSP_DBG("t30: TCF: local, none over T.38: %s\n",
			ok ? "ok" : "failed");
	else
		DSP_DBG("t30: TCF: %" PRId32 " zeros in a row (of %" PRId32
			"): %s\n", max_zero_run, bps * 3 / 2,
			ok ? "ok" : "failed");
	stop_fast();
	new_frames();
	add_frame(ok ? FCF_CFR : FCF_FTT, nullptr, 0);
	if (ok) {
		tries = 0;
		host_event(T30_EV_TRAINED, 0);
		send_frames(S_RX_PAGE);      /* start_page_rx after */
	} else {
		send_frames(S_WAIT_DCS);
	}
}

/* the coding of the DCS's pages (with ECM): a binary file (bit 53),
   T.44 (bits 92-94, its layers' coders as the other bits say, bit
   119 its image layers in YCC), T.42 (bit 68), T.43 (bit 36), T.85
   (bit 78; not when cfg.no_t43), else MH or MR */
void T30::dcs_coding(const unsigned char *fif, s16 len)
{
	s16 mode = get_bit(fif, len, 92) | get_bit(fif, len, 93) << 1 |
		get_bit(fif, len, 94) << 2;
	bft = ecm_on && cfg.bft && get_bit(fif, len, 53);
	/* (bit 68 0: MRCbw, T.4 H.5.5) */
	mrc = ecm_on && !bft && mode ? get_bit(fif, len, 68) ? 1 + get_bit(fif, len, 69) : 3 : 0;
	mrc_mode = mrc ? mode : 0;
	mrc_ycc = mrc && mrc != 3 && get_bit(fif, len, 119);
	jpeg_ycc = ecm_on && !bft && !mrc && get_bit(fif, len, 127);
	jpeg = jpeg_ycc ? 2 : ecm_on && !bft && !mrc && get_bit(fif, len, 68) ?
		1 + get_bit(fif, len, 69) : 0;
	jpeg_bits = jpeg && !jpeg_ycc && get_bit(fif, len, 71) ? 12 : 8;
	t43 = ecm_on && !bft && !mrc && !jpeg && !cfg.no_t43 && get_bit(fif, len, 36) ?
		1 + get_bit(fif, len, 69) : 0;
	t85 = ecm_on && !bft && !mrc && dcs_t85(fif, len);
	mmr = ecm_on && !bft && !mrc && !jpeg && !t43 && !t85 && get_bit(fif, len, 31);
}

/* the coding, for the log */
const char *T30::coding_name() const
{
	return bft ? "binary file" : mrc == 3 ? "T.44 black and white" : mrc == 2 ? "T.44 colour" :
		mrc ? "T.44 grey" :
		jpeg_ycc ? "JPEG sYCC" : jpeg == 2 ? "JPEG colour" : jpeg ? "JPEG grey" :
		t43 == 2 ? "T.43 colour" : t43 ? "T.43 grey" :
		t85 ? "T.85" : mmr ? "MMR" : mr ? "MR" : "MH";
}

/* a DCS: the rate and page settings the sender chose; the TCF follows
   (a DCS with a rate we don't know is ignored) */
void T30::got_dcs(const unsigned char *fif, s16 len)
{
	u16 v = get_bit(fif, len, 11) | get_bit(fif, len, 12) << 1 |
		     get_bit(fif, len, 13) << 2 | get_bit(fif, len, 14) << 3;
	s16 k;
	if (v34_on) {
		/* V.34: its rate the modem's, no TCF; ECM only (T.30
		   Annex F) */
		fine = get_bit(fif, len, 15);
		mr = get_bit(fif, len, 16);
		width = dcs_width(fif, len);
		length = dcs_length(fif, len);
		duplex = dcs_duplex(fif, len);
		ecm_on = cfg.ecm && get_bit(fif, len, 27);
		dcs_coding(fif, len);
		ecm_size = get_bit(fif, len, 28) ? 64 : 256;
		ecm_long_train = 0;
		DSP_DBG("t30: DCS on V.34: %s, %s%s\n",
			fine ? "fine" : "standard",
			coding_name(),
			ecm_on ? ", ECM" : "");
		if (!ecm_on) {
			send_dcn(T30_ERR_INCOMPATIBLE);
			return;
		}
		tries = 0;
		new_frames();
		add_frame(FCF_CFR, nullptr, 0);
		host_event(T30_EV_TRAINED, 0);
		send_frames(S_RX_PAGE);
		return;
	}
	for (k = 0; k < NRATES; k++)
		if (rates[k].bits == v)
			break;
	if (k == NRATES) {
		DSP_DBG("t30: DCS with unknown rate %x\n", v);
		return;
	}
	if (rates[k].bps < cfg.min_bps) {
		/* slower than the configuration permits */
		DSP_DBG("t30: DCS at %" PRId32 " bit/s, below %" PRId32 "\n",
			rates[k].bps, cfg.min_bps);
		send_dcn(T30_ERR_TRAINING);
		return;
	}
	rate = k;
	fine = get_bit(fif, len, 15);
	mr = get_bit(fif, len, 16);
	width = dcs_width(fif, len);
	length = dcs_length(fif, len);
	duplex = dcs_duplex(fif, len);
	ecm_on = cfg.ecm && get_bit(fif, len, 27);
	dcs_coding(fif, len);
	ecm_size = get_bit(fif, len, 28) ? 64 : 256;
	ecm_long_train = 0;
	DSP_DBG("t30: DCS: %" PRId32 " bit/s, %s, %s%s\n", rates[k].bps,
		fine ? "fine" : "standard",
		coding_name(), ecm_on ? ", ECM" : "");
	/* T.38 with local TCF (method 1, T.38 clause 8): none comes, the
	   far gateway checked it on its own line: CFR now */
	if (cfg.t38 && cfg.t38_local_tcf) {
		tcf_done();
		return;
	}
	/* the training check follows on the fast modulation */
	zero_run = max_zero_run = tcf_trained = 0;
	zero(mem);
	start_fast(0);
	set_state(S_RX_TCF);
	start_timer(T4_MS + 1500);
}

/* a message came (its frames up to the final one): the remote's
   identity, DCN, the DIS for the sender, and the answering machine's
   handling of the sender's commands */
void T30::rx_message()
{
	s16 k, fcf = 0, last = nmsg - 1;
	const unsigned char *fif = nullptr;
	s16 fif_len = 0;

	/* the identity, then the command */
	for (k = 0; k < nmsg; k++) {
		s16 f = msg[k][2] & 0xfe;
		s16 raw = msg[k][2];
		if (msg_len[k] <= 3)
			continue;
		if (raw == FCF_NSF || raw == FCF_NSC || f == FCF_NSS) {
			keep_nsf(raw == FCF_NSF ? remote_nsf : raw == FCF_NSC ?
				 remote_nsc : remote_nss,
				 raw == FCF_NSF ? &remote_nsf_len :
				 raw == FCF_NSC ? &remote_nsc_len :
				 &remote_nss_len, msg[k] + 3, msg_len[k] - 3);
		} else if (raw == FCF_PWD || raw == FCF_SEP) {
			/* (the DTC's group: no X bit, the whole octet) */
			if (raw == FCF_SEP && cfg.take_sep)
				get_ident(remote_sep, msg[k] + 3, msg_len[k] - 3);
			else if (raw == FCF_PWD && cfg.take_pwd)
				get_ident(remote_pwd, msg[k] + 3, msg_len[k] - 3);
		} else if (f == FCF_TSI || f == FCF_CSI) {
			get_ident(remote_ident, msg[k] + 3,
				  msg_len[k] - 3);
		} else if (f == FCF_SUB && cfg.take_sub) {
			get_ident(remote_sub, msg[k] + 3, msg_len[k] - 3);
		} else if (f == FCF_SID && cfg.take_pwd) {
			get_ident(remote_pwd, msg[k] + 3, msg_len[k] - 3);
		}
	}
	fcf = msg[last][2] & 0xfe;
	if (msg[last][2] == FCF_DTC)
		fcf = FCF_DTC;
	fif = msg[last] + 3;
	fif_len = msg_len[last] > 3 ? msg_len[last] - 3 : 0;
	DSP_DBG("t30: received fcf %02x (%d frames) in %s\n", fcf, nmsg,
		state_name[state]);
	if (state == S_HOST && fcf != FCF_DCN &&
	    (waiting == T30_WAIT_RESPONSE || waiting == T30_WAIT_RESUME))
		return;         /* (its PRI-Q again; the interrupt) */

	if (fcf == FCF_DCN) {
		stop_fast();
		if (pri_sent && !cfg.sending)
			interrupt = 3;  /* it did not take our PIP or PIN */
		if (cfg.sending)
			finish(T30_ERR_HANGUP);
		else
			finish(pages ? T30_OK : T30_ERR_HANGUP);
		return;
	}
	if (cfg.sending) {
		/* the calling machine */
		switch (fcf) {
		case FCF_DIS:
			if (fif_len > static_cast<s16>(sizeof(dis)))
				fif_len = sizeof(dis);
			memcpy(dis, fif, fif_len);
			dis_len = fif_len;
			break;
		}
		return;         /* the rest in the sender's own handler */
	}

	/* the answering machine */
	switch (fcf) {
	case FCF_DTC:
		/* polled: we send the document, the DTC our DIS */
		if (!cfg.polled || (state != S_WAIT_DCS && state != S_CED))
			break;
		if (fif_len > static_cast<s16>(sizeof(dis)))
			fif_len = sizeof(dis);
		memcpy(dis, fif, fif_len);
		dis_len = fif_len;
		DSP_DBG("t30: DTC: polled, we send\n");
		cfg.sending = 1;
		got_dis();
		break;
	case FCF_DCS:
		got_dcs(fif, fif_len);
		break;
	case FCF_PPS:
		if (state == S_RX_ECM)
			ecm_block_end();
		got_pps(fif, fif_len);
		break;
	case FCF_CTC:
		/* continue to correct, maybe at another rate: the frames
		   again after a long training */
		if (fif_len >= 2) {
			u16 v = (fif[1] >> 2) & 0xf;
			for (k = 0; k < NRATES; k++)
				if (rates[k].bits == v) {
					rate = k;
					break;
				}
		}
		if (state == S_RX_ECM)
			ecm_block_end();
		ecm_long_train = 1;
		ecm_respond(FCF_CTR, nullptr, 0, S_RX_ECM);
		break;
	case FCF_EOR:
		/* the sender gives up on the block: what came of it is
		   lost; the page ends if it says so */
		if (state == S_RX_ECM)
			ecm_block_end();
		for (k = 0; k < ECM_FRAMES; k++)
			ecm_rx_len[k] = -1;
		ecm_rx_frames = -1;
		ecm_rx_redo = 0;
		ecm_block++;
		if (fif_len >= 1 && (fif[0] & 0xfe) != FCF_NULL && pri_req) {
			/* the host's interrupt: PIN (Figure 5-2q) */
			s16 f2 = fif[0] & 0xfe;
			enum state next_ = ecm_page_end(f2);
			pri_req = 0;
			if (is_pri(f2)) {
				interrupt = 2;
				ecm_respond(FCF_PIN, nullptr, 0, S_PRI);
			} else {
				pri_sent = 1;
				ecm_respond(FCF_PIN, nullptr, 0,
					    next_ == S_CED ? S_WAIT_DCS : next_);
			}
			break;
		}
		ecm_respond(FCF_ERR, nullptr, 0,
			    fif_len >= 1 && (fif[0] & 0xfe) != FCF_NULL ?
			    ecm_page_end(fif[0] & 0xfe) : S_RX_ECM);
		break;
	case FCF_RR:
		/* the sender missed our answer */
		if (last_resp)
			ecm_respond(last_resp, last_resp_fif, last_resp_len,
				    last_resp_next);
		break;
	case FCF_MPS: case FCF_EOP: case FCF_EOM:
	case FCF_PRI_MPS: case FCF_PRI_EOP: case FCF_PRI_EOM:
		/* the same command again with nothing since our MCF (no
		   page's training found; the fast receiver's carrier detector
		   also takes the V.21 command for a carrier): the sender
		   missed our MCF, and gets it again, as spandsp does (not
		   RTN, which has it send the page we have once more) */
		if ((post_resp == FCF_MCF || post_resp == FCF_PIP) &&
		    fcf == post_fcf &&
		    state == post_state &&
		    (state != S_RX_PAGE || !page_heard)) {
			DSP_DBG("t30: the post-page command again: our %02x "
				"again\n", post_resp);
			new_frames();
			add_frame(post_resp, nullptr, 0);
			send_frames(post_state == S_WAIT_DCS ? S_CED :
				    post_state);
			break;
		}
		if (pri_sent && is_pri(fcf)) {
			/* our PIP or PIN, and its PRI-Q: it takes the
			   interrupt */
			pri_sent = 0;
			interrupt = post_resp == FCF_PIP ? 1 : 2;
			stop_fast();
			suspend();
			break;
		}
		if (state == S_RX_PAGE && rx_page_on) {
			/* the page ended without our seeing the carrier go */
			page_done();
		}
		{
			s16 base = fcf == FCF_MPS || fcf == FCF_PRI_MPS ? 0 :
				fcf == FCF_EOM || fcf == FCF_PRI_EOM ? 1 : 2;
			s16 pri = is_pri(fcf) && cfg.interrupts && !ecm_on;
			if (page_ok)
				host_event(T30_EV_POST, base + (pri ? 3 : 0));
			if (pri || (cfg.hold_post && page_ok && !ecm_on)) {
				/* the host (the operator) says, T3 at most
				   (Figure 5-2d) */
				pri_fcf = fcf;
				host_wait(T30_WAIT_RESPONSE,
					  &T30::pri_response);
				start_timer(T3_MS);
				break;
			}
		}
		post_respond(fcf, pri_req && !ecm_on);
		break;
	default:
		break;
	}
}

/* the procedure interrupt agreed: the machine stops for the host
   (T30_WAIT_RESUME, no time limit) */
void T30::suspend()
{
	DSP_DBG("t30: procedure interrupt (%d)\n", interrupt);
	set_state(S_HOST);
	waiting = T30_WAIT_RESUME;
	after_host = nullptr;
	timer = 0;
	host_event(T30_EV_INTERRUPT, interrupt);
}

/* the host's answer to a PRI-Q (or T3 went by): PIP or PIN if it asked
   for the interrupt (t30_interrupt()), else MCF or RTN */
void T30::pri_response()
{
	post_respond(pri_fcf, pri_req);
}

/* our response to the post-page command fcf: pri, PIP or PIN (after a
   PRI-Q, then the interrupt; else the remote's PRI-Q may follow);
   else MCF, or RTN for a bad page */
void T30::post_respond(s16 fcf, s16 pri)
{
	pri_req = 0;
	pri_sent = 0;
	new_frames();
	if (pri) {
		const bool pip = page_ok && !pri_pin;
		add_frame(pip ? FCF_PIP : FCF_PIN, nullptr, 0);
		post_resp = pip ? FCF_PIP : FCF_PIN;
		post_fcf = fcf;
		if (is_pri(fcf)) {
			interrupt = pip ? 1 : 2;
			send_frames(S_PRI);
			page_ok = 0;
			return;
		}
		/* (then as for MCF or RTN, if the remote does not take
		   it) */
		pri_sent = 1;
	} else {
		add_frame(page_ok ? FCF_MCF : FCF_RTN, nullptr, 0);
		post_resp = page_ok ? FCF_MCF : FCF_RTN;
		post_fcf = fcf;
	}
	if (!page_ok) {
		post_state = S_WAIT_DCS;
		send_frames(S_WAIT_DCS);     /* it retrains */
	} else if (fcf == FCF_MPS || fcf == FCF_PRI_MPS) {
		post_state = S_RX_PAGE;
		send_frames(S_RX_PAGE);
	} else if (fcf == FCF_EOP || fcf == FCF_PRI_EOP) {
		eop_acked = 1;
		post_state = S_WAIT_DCN;
		send_frames(S_WAIT_DCN);
	} else if (pri_sent) {
		/* EOM after our PIP: its PRI-EOM, or our DIS after T4 */
		post_state = S_WAIT_DCS;
		send_frames(S_WAIT_DCS);
	} else {
		post_state = S_WAIT_DCS;     /* after DIS */
		send_frames(S_CED);          /* EOM: phase B again */
	}
	page_ok = 0;
}


/*
 *    sending: the calling machine
 */

/* the page for the line, in MR if the remote takes it (else MH): rows
   filled to the minimum scan line time at the call's rate, RTC at the
   end */
void T30::encode_page()
{
	s32 bps = rates[rate].bps;
	page_bits.release();
	if (mr)
		page.encode_mr(&page_bits, fine ? 4 : 2, min_ms * bps / 1000, 0, 1, unc);
	else
		page.encode_mh(&page_bits, min_ms * bps / 1000, 0, 1);
	page_pos = 0;
}

/* fast transmitter callback: the bits of the page */
static s16 page_get_bit(void *ctx)
{
	T30 *t = static_cast<T30*>(ctx);
	if (t->page_pos >= t->page_bits.n)
		return FAX_BIT_END;
	return t4_bits_get(&t->page_bits, t->page_pos++);
}

/* fast transmitter callback: the zeros of the TCF */
static s16 tcf_get_bit(void *ctx)
{
	T30 *t = static_cast<T30*>(ctx);
	if (t->tcf_bits <= 0)
		return FAX_BIT_END;
	t->tcf_bits--;
	return 0;
}

/* the training check: 1.5 s of zeros at the chosen rate */
void T30::send_tcf()
{
	tcf_bits = rates[rate].bps * 3 / 2;       /* 1.5 s */
	if (cfg.t38)
		t38_start(T38_TX_TCF);
	else
		tx.init(rates[rate].mod, 0, srate, tcf_get_bit, this);
	tx_on = 1;
	set_state(S_TCF);
}

/* TSI and DCS: the rate, resolution, length and scan time chosen, and
   ECM; the TCF follows */
void T30::send_dcs()
{
	unsigned char fif[16] = { 0 }, id[20];
	u16 v = v34_on ? 0 : rates[rate].bits;  /* (V.34: not used) */
	s16 len = 3;

	set_bit(fif, 10);
	if (v & 1) set_bit(fif, 11);
	if (v & 2) set_bit(fif, 12);
	if (v & 4) set_bit(fif, 13);
	if (v & 8) set_bit(fif, 14);
	if (fine)
		set_bit(fif, 15);
	if (width == T4_WIDTH_B4)
		set_bit(fif, 17);
	else if (width == T4_WIDTH_A3)
		set_bit(fif, 18);
	/* the recording length (bits 19 and 20): unlimited (0 1) when the
	   DIS offers it, else B4 (1 0) when it offers A4 and B4, else A4
	   (0 0) */
	if (get_bit(dis, dis_len, 20))
		set_bit(fif, 20);
	else if (get_bit(dis, dis_len, 19))
		set_bit(fif, 19);
	length = dcs_length(fif, 3);
	/* with ECM the rows need no fill */
	dcs_min_ms(fif, ecm_on ? 0 : min_ms);
	if (ecm_on) {
		set_bit(fif, 24);
		set_bit(fif, 27);               /* bit 28 0: 256 octets */
		len = 4;
		if (bft) {
			t85_octets(fif);
			set_bit(fif, 53);       /* a binary file (T.434) */
			len = 10;
		} else if (mrc) {
			/* T.44: the mask in T.85 or MH (mode 4: JBIG2), the
			   images in JPEG (T.30 J.6: the coders used, all of
			   them) */
			t85_octets(fif);
			if (mrc != 3) {
				/* (MRCbw: no image coders; bit 115 0) */
				set_bit(fif, 68);
				if (mrc == 2)
					set_bit(fif, 69);
				set_bit(fif, 70);
			}
			if (get_bit(dis, dis_len, 78))
				set_bit(fif, 78);
			set_bit(fif, 80);
			set_bit(fif, 88);
			/* the mode (bits 92-94, bit 92 the LSB) */
			if (mrc_mode & 1)
				set_bit(fif, 92);
			if (mrc_mode & 2)
				set_bit(fif, 93);
			if (mrc_mode & 4)
				set_bit(fif, 94);
			len = 12;
			if (mrc_mode >= 4) {
				/* T.45 (bit 116), SharedDataMemory level 1
				   (bits 117-118: 0, 1), T.89 profile 2
				   (bits 124-126: 0, 1, 0: Huffman coded
				   symbols, shared) */
				set_bit(fif, 96);
				set_bit(fif, 104);
				set_bit(fif, 112);
				if (mrc != 3)
					set_bit(fif, 116);
				set_bit(fif, 118);
				set_bit(fif, 120);
				set_bit(fif, 125);
				len = 16;
			}
			if (mrc_ycc) {
				/* the image layers in YCC (bit 119, Table 2
				   bits 3 to 5) */
				fif_extend(fif, &len, 15);
				set_bit(fif, 119);
			}
		} else if (jpeg && jpeg_ycc) {
			/* sYCC JPEG (Annex K, Note 82: bits 68 to 77 and
			   the colour resolutions 0) */
			t85_octets(fif);
			len = 10;
			fif_extend(fif, &len, 16);
			set_bit(fif, 127);
		} else if (jpeg) {
			t85_octets(fif);
			set_bit(fif, 68);       /* JPEG */
			if (jpeg == 2)
				set_bit(fif, 69);       /* colour (4:1:1) */
			if (jpeg_bits == 12)
				set_bit(fif, 71);       /* 12 bits (SOF1,
							   its own tables) */
			else
				set_bit(fif, 70);       /* T.81's K.3 to K.6 */
			len = 10;
		} else if (t43) {
			set_bit(fif, 36);       /* T.43 (bit 68 0; bit 37 0:
						   stripes interleaved) */
			if (t43 == 2)
				set_bit(fif, 69);       /* colour */
			t85_octets(fif);
			len = 10;
		} else if (t85) {
			t85_octets(fif);
			set_bit(fif, 78);       /* L0 128 (bit 79 0) */
			len = 10;
		}
	}
	/* black and white pages: MMR (T.6, with ECM), MR or MH */
	if (!(ecm_on && (bft || mrc || jpeg || t43 || t85))) {
		if (ecm_on && mmr)
			set_bit(fif, 31);
		else if (mr)
			set_bit(fif, 16);
		if (unc && ((ecm_on && mmr) || mr)) {
			set_bit(fif, 24);
			set_bit(fif, 26);       /* the uncompressed mode */
			if (len < 4)
				len = 4;
		}
	}
	/* double-sided pages (bits 113 and 114): the mode of our pages
	   when the DIS has it */
	duplex = cfg.duplex == 2 && get_bit(dis, dis_len, 114) ? 2 :
		cfg.duplex == 1 && get_bit(dis, dis_len, 113) ? 1 : 0;
	if (duplex) {
		fif_extend(fif, &len, 15);
		set_bit(fif, duplex == 2 ? 114 : 113);
	}
	DSP_DBG("t30: DCS: %" PRId32 " bit/s, %s, min scan %d ms%s%s\n",
		rates[rate].bps, fine ? "fine" : "standard",
		ecm_on ? 0 : min_ms, ecm_on ? ", ECM, " : "",
		ecm_on ? coding_name() : "");
	fif_log("DCS", fif, len);
	new_frames();
	add_nsf(FCF_NSS);
	add_frame(FCF_TSI, id, put_ident(id, cfg.ident));
	/* the subaddress and the sender's password, if the receiver takes
	   them */
	if (cfg.sub && *cfg.sub && get_bit(dis, dis_len, 49))
		add_frame(FCF_SUB, id, put_ident(id, cfg.sub));
	if (cfg.pwd && *cfg.pwd && get_bit(dis, dis_len, 50))
		add_frame(FCF_SID, id, put_ident(id, cfg.pwd));
	add_frame(FCF_DCS, fif, len);
	/* the TCF after a gap; none on V.34 (its CFR comes at once), nor
	   on T.38 with local TCF (method 1, T.38 clause 8: the far
	   gateway makes it on its own line) */
	send_frames(v34_on || (cfg.t38 && cfg.t38_local_tcf) ?
		    S_WAIT_CFR : S_TCF);
}

/* the page on the fast modulation (V.17 with the short training) */
void T30::send_page()
{
	if (cfg.host && !have_page && !host_page(&T30::send_page))
		return;
	encode_page();
	DSP_DBG("t30: page %d: %" PRId32 " rows, %zu bits\n", pages + 1,
		page.rows, page_bits.n);
	if (cfg.t38)
		t38_start(T38_TX_PAGE);
	else
		tx.init(rates[rate].mod, rates[rate].family == 2, srate,
			page_get_bit, this);
	tx_on = 1;
	set_state(S_PAGE);
}

/* the next page of the document into next; 1 if there is one */
s16 T30::load_next()
{
	while (!have_next && cfg.next_page && cfg.next_page(cfg.ctx, &next) == 1) {
		if (left_out(next))
			next.release();
		else
			have_next = 1;
	}
	return have_next;
}

/* a binary file the remote can't take (its DIS known): left out, and
   counted */
bool T30::left_out(const T4Page &p)
{
	if (p.file.empty() || !dis_len || page_bft(p))
		return false;
	DSP_DBG("t30: a binary file of %zu octets left out: the remote %s\n",
		p.file.size(), !ecm_on ? "has no ECM" : "takes none");
	files_left_out++;
	return true;
}

/* what follows the page: EOP, MPS, or EOM (another resolution needs
   another DCS: phase B again); the host's, -1 while it has none */
s16 T30::post_command()
{
	if (cfg.host) {
		s16 p = cfg.post_page ? cfg.post_page(cfg.ctx) : 2;
		return p < 0 ? -1 : p == 0 ? FCF_MPS : p == 1 ? FCF_EOM :
			FCF_EOP;
	}
	s16 more = load_next();
	return !more ? FCF_EOP :
		page_bft(next) != bft ||
		(!bft && (next.fine != 0) != (fine != 0)) ||
		(!bft && next.width != src_width) ||
		page_jpeg(next) != jpeg || page_t43(next) != t43 ||
		page_mrc(next) != mrc ? FCF_EOM : FCF_MPS;
}

/* the command after a page (EOP, MPS or EOM), MCF and the rest wanted */
void T30::send_post_page()
{
	s16 c = post_command();
	if (c < 0) {
		host_wait(T30_WAIT_POST, &T30::send_post_page);
		return;
	}
	last_post = c;
	if (pri_req && !ecm_on) {
		pri_sent = 1;
		pri_req = 0;
	}
	new_frames();
	add_frame(pri_sent ? pri_of(c) : c, nullptr, 0);
	send_frames(S_WAIT_MCF);
}

/* the DIS came: what the call can do */
s16 T30::choose()
{
	s16 k;
	for (k = 0; k < NRATES; k++)
		if (rates[k].bps <= cfg.max_bps &&
		    rates[k].bps >= cfg.min_bps &&
		    modem_ok(family_modem(rates[k].family)) &&
		    dis_rate_ok(dis, dis_len, &rates[k]))
			break;
	if (k == NRATES)
		return -1;
	rate = k;
	min_ms = dis_min_ms(dis, dis_len);
	ecm_on = cfg.ecm && get_bit(dis, dis_len, 27);
	t85 = ecm_on && !cfg.no_t85 && get_bit(dis, dis_len, 78);
	/* MH, or the two dimensional codings the remote has (T.4 4.2,
	   T.6: with ECM only) */
	mr = !cfg.mh_only && get_bit(dis, dis_len, 16);
	mmr = ecm_on && !cfg.mh_only && get_bit(dis, dis_len, 31);
	/* rows in the uncompressed mode where shorter, in MR and MMR, if
	   the remote takes them (T.4 Table 5) */
	unc = (mr || mmr) && !cfg.no_unc && get_bit(dis, dis_len, 26);
	ecm_size = ECM_SIZE;
	if (v34_on && !ecm_on)
		return -1;      /* (T.30 Annex F: ECM only) */
	return 0;
}

/* the rate after this one in rates[] that the remote has (not below
   min_bps, on a permitted modem), -1 if none: after FTT, and with the
   CTC of ECM */
s16 T30::fallback_rate() const
{
	for (s16 k = rate + 1; k < NRATES; k++)
		if (rates[k].bps >= cfg.min_bps &&
		    modem_ok(family_modem(rates[k].family)) &&
		    dis_rate_ok(dis, dis_len, &rates[k]))
			return k;
	return -1;
}

/* the next page (if any) becomes the one to send */
void T30::next_page_or_end()
{
	if (have_page)
		page.release();
	have_page = 0;
	if (have_next) {
		page = std::move(next);
		have_page = 1;
		have_next = 0;
	}
}

/* the widest of A3, B4 and A4 up to w (pels) that the remote takes
   (DIS bits 17 and 18: 1 0 A4 and B4, 0 1 A4, B4 and A3) and cfg.wide
   lets us send; T4_WIDTH for any other w */
s16 T30::fit_width(s16 w) const
{
	s16 m = remote_width_of();
	if (cfg.wide == 2 && m > T4_WIDTH_B4)
		m = T4_WIDTH_B4;
	else if (!cfg.wide)
		m = T4_WIDTH;
	if (w == T4_WIDTH_A3 && m >= T4_WIDTH_A3)
		return T4_WIDTH_A3;
	if ((w == T4_WIDTH_A3 || w == T4_WIDTH_B4) && m >= T4_WIDTH_B4)
		return T4_WIDTH_B4;
	return T4_WIDTH;
}

/* the widest page that the remote's DIS takes (pels) */
s16 T30::remote_width_of() const
{
	s16 b17 = get_bit(dis, dis_len, 17), b18 = get_bit(dis, dis_len, 18);
	return !b17 && b18 ? T4_WIDTH_A3 : b17 && !b18 ? T4_WIDTH_B4 :
		T4_WIDTH;
}

/* the page settings to tell in the DCS */
void T30::page_settings()
{
	if (cfg.host)
		return;         /* (host_dcs()) */
	width = T4_WIDTH;
	src_width = page.width;
	bft = page_bft(page);
	jpeg = page_jpeg(page);
	jpeg_ycc = jpeg && cfg.jpeg_ycc && get_bit(dis, dis_len, 127);
	jpeg_bits = jpeg && !jpeg_ycc && cfg.jpeg_bits == 12 &&
		get_bit(dis, dis_len, 71) ? 12 : 8;
	t43 = page_t43(page);
	mrc = page_mrc(page);
	mrc_mode = mrc == 3 ? dis_mrcbw_mode() : mrc ? dis_mrc_mode() : 0;
	mrc_ycc = mrc && mrc != 3 && cfg.mrc_ycc && get_bit(dis, dis_len, 119);
	if (bft)
		return;
	if (jpeg || t43 || mrc) {
		fine = 1;       /* 200 by 200 pels an inch */
		return;
	}
	fine = page.fine && get_bit(dis, dis_len, 15);
	if (page.fine && !fine) {
		/* the remote takes only standard: every other row */
		T4Page p;
		s32 y;
		s16 s = T4_STRIDE(page.width);
		p.init(page.width, 0);
		for (y = 0; y < page.rows; y += 2)
			p.add_row(page.bits.data() +
				  static_cast<size_t>(y) * s);
		page.release();
		page = std::move(p);
	}
	/* B4 and A3 (T.4 2.2) in MH, MR and MMR, as far as the remote
	   takes them (DIS bits 17 and 18: 1 0 A4 and B4, 0 1 A4, B4 and
	   A3); narrower if not */
	s16 w = t85 ? T4_WIDTH : fit_width(page.width);
	if (w != page.width) {
		T4Page p;
		p.init(w, page.fine);
		p.fit(&page, 1);
		page.release();
		page = std::move(p);
	}
	width = w;
}

/* the calling machine: a message came, what follows from it in each
   state */
void T30::sender_message()
{
	s16 fcf = msg[nmsg - 1][2] & 0xfe;

	switch (state) {
	case S_CNG:
		/* a poller's DIS after EOM has its X bit: it is the DTC's
		   octet; polled, we take it as the DIS */
		if (fcf == FCF_DIS && msg[nmsg - 1][2] == FCF_DTC &&
		    cfg.polled) {
			s16 n = msg_len[nmsg - 1] > 3 ? msg_len[nmsg - 1] - 3 : 0;
			if (n > static_cast<s16>(sizeof(dis)))
				n = sizeof(dis);
			memcpy(dis, msg[nmsg - 1] + 3, n);
			dis_len = n;
			got_dis();
		} else if (fcf == FCF_DIS && msg[nmsg - 1][2] != FCF_DTC) {
			got_dis();
		}
		break;
	case S_WAIT_CFR:
		if (fcf == FCF_CFR) {
			tries = 0;
			page_tries = 0;
			ecm_long_train = 0;
			host_event(T30_EV_TRAINED, 0);
			gap_then(RESPONSE_GAP_MS, ecm_on ? &T30::start_ecm_page :
				 &T30::send_page);
		} else if (fcf == FCF_FTT) {
			/* a lower rate the remote has (not below
			   min_bps) */
			s16 k = fallback_rate();
			if (k < 0) {
				send_dcn(T30_ERR_TRAINING);
				break;
			}
			rate = k;
			tries = 0;
			gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
		} else if (fcf == FCF_DIS) {
			/* it didn't get our DCS */
			gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
		}
		break;
	case S_WAIT_MCF:
		if ((fcf == FCF_PIP || fcf == FCF_PIN) &&
		    (cfg.interrupts || pri_sent)) {
			/* a procedure interrupt: ours that it took, or its
			   own (then our PRI-Q says we take it, Figure
			   5-2c) */
			interrupt = fcf == FCF_PIP ? 1 : 2;
			if (fcf == FCF_PIP) {
				/* (the page went; T30_EV_INTERRUPT says
				   so) */
				pages++;
				next_page_or_end();
			}
			if (pri_sent) {
				pri_sent = 0;
				suspend();
			} else {
				new_frames();
				add_frame(pri_of(last_post), nullptr, 0);
				send_frames(S_PRI);
			}
			break;
		}
		pri_sent = 0;
		if (fcf == FCF_MCF || fcf == FCF_RTP || fcf == FCF_PIP) {
			pages++;
			tries = 0;
			page_tries = 0;
			next_page_or_end();
			host_event(T30_EV_PAGE_SENT, last_post == FCF_MPS ? 0 :
				   last_post == FCF_EOM ? 1 : 2);
			if (last_post == FCF_EOP) {
				send_dcn(T30_OK);
			} else if (last_post == FCF_EOM) {
				/* the receiver sends a DIS again */
				cng = 0;
				set_state(S_CNG);
				start_timer(T1_MS);
			} else if (fcf == FCF_MCF) {
				page_settings();
				gap_then(RESPONSE_GAP_MS, &T30::send_page);
			} else {
				page_settings();
				gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
			}
		} else if (fcf == FCF_RTN || fcf == FCF_PIN) {
			/* send it again, after training again */
			if (++page_tries >= TRIES) {
				send_dcn(T30_ERR_PAGE);
				break;
			}
			tries = 0;
			gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
		} else if (fcf == FCF_CRP) {
			gap_then(RESPONSE_GAP_MS, &T30::send_post_page);
		}
		break;
	case S_WAIT_PPS_RESP:
		if (ecm_last && (fcf == FCF_PIP || fcf == FCF_PIN) &&
		    (cfg.interrupts || pri_sent)) {
			/* a procedure interrupt (T.30 A.6.2): ours that it
			   took, or its own (then our PPS-PRI-Q says we take
			   it) */
			unsigned char f[4];
			f[0] = static_cast<unsigned char>(pri_of(last_post) | x_bit);
			f[1] = static_cast<unsigned char>(ecm_page);
			f[2] = static_cast<unsigned char>(ecm_block);
			f[3] = static_cast<unsigned char>(ecm_frames - 1);
			interrupt = fcf == FCF_PIP ? 1 : 2;
			tries = 0;
			rnr_count = 0;
			if (fcf == FCF_PIP) {
				/* (the page went; T30_EV_INTERRUPT says
				   so) */
				if (bft)
					files++;
				else
					pages++;
				ecm_page++;
				page_tries = 0;
				next_page_or_end();
			}
			if (pri_sent) {
				pri_sent = 0;
				suspend();
			} else {
				new_frames();
				add_frame(FCF_PPS, f, 4);
				send_frames(S_PRI);
			}
			break;
		}
		if (fcf == FCF_PIP)
			fcf = FCF_MCF;  /* (an interrupt we do not take) */
		if (fcf == FCF_ERR && ecm_eor) {
			/* our EOR taken: on as after MCF, the frames it
			   still lacks lost (T.30 Annex A) */
			DSP_DBG("t30: ERR: block %d given up\n", ecm_block);
			ecm_lost = 1;
			fcf = FCF_MCF;
		}
		if (fcf == FCF_MCF)
			pri_sent = 0;
		if (fcf == FCF_MCF) {
			tries = 0;
			rnr_count = 0;
			ecm_eor = 0;
			if (!ecm_last) {
				/* the next block of the page */
				ecm_doc_pos += static_cast<size_t>(ecm_frames) *
					       ecm_size;
				ecm_block++;
				gap_then(RESPONSE_GAP_MS,
					 &T30::start_ecm_block);
				break;
			}
			/* the page is through */
			if (bft)
				files++;
			else
				pages++;
			ecm_page++;
			page_tries = 0;
			next_page_or_end();
			host_event(T30_EV_PAGE_SENT, last_post == FCF_MPS ? 0 :
				   last_post == FCF_EOM ? 1 : 2);
			if (last_post == FCF_EOP) {
				send_dcn(ecm_lost ? T30_ERR_PAGE : T30_OK);
			} else if (last_post == FCF_EOM) {
				cng = 0;
				set_state(S_CNG);
				start_timer(T1_MS);
			} else {
				page_settings();
				gap_then(RESPONSE_GAP_MS,
					 &T30::start_ecm_page);
			}
		} else if (fcf == FCF_PPR && !ecm_eor) {
			s16 k, any = 0;
			const unsigned char *map = msg[nmsg - 1] + 3;
			s16 map_len = msg_len[nmsg - 1] - 3;
			tries = 0;
			rnr_count = 0;
			zero(ecm_send);
			for (k = 0; k < ecm_frames && k / 8 < map_len; k++)
				if (map[k / 8] >> (k % 8) & 1) {
					ecm_send[k / 8] |= 1 << (k % 8);
					any = 1;
				}
			DSP_DBG("t30: PPR %d for block %d\n", ppr_count + 1,
				ecm_block);
			if (!any) {
				/* nothing it lacks: ask again */
				gap_then(RESPONSE_GAP_MS, &T30::send_pps);
			} else if (++ppr_count >= ECM_PPRS) {
				/* the fourth PPR for the block (T.30 Annex
				   A): CTC at the next rate down, as after
				   FTT; at the lowest EOR (and on V.34,
				   whose rate is not CTC's) */
				s16 k = v34_on ? -1 : fallback_rate();
				if (k >= 0) {
					rate = k;
					gap_then(RESPONSE_GAP_MS,
						 &T30::send_ctc);
				} else {
					gap_then(RESPONSE_GAP_MS,
						 &T30::send_eor);
				}
			} else {
				gap_then(RESPONSE_GAP_MS,
					 &T30::send_ecm_burst);
			}
		} else if (fcf == FCF_RNR) {
			/* not ready: ask again, until T5 (60 s from the
			   first RNR) */
			if (rnr_count++ == 0)
				t5_start = clock;
			if (clock - t5_start >= ms2samples(T5_MS, srate)) {
				DSP_DBG("t30: T5: the receiver busy for 60 s\n");
				send_dcn(T30_ERR_NO_RESPONSE);
			} else
				gap_then(1000, &T30::send_rr);
		} else if (fcf == FCF_CRP) {
			gap_then(RESPONSE_GAP_MS, ecm_eor ? &T30::send_eor :
				 &T30::send_pps);
		} else if (fcf == FCF_RTN || fcf == FCF_PIN) {
			/* not an ECM receiver after all */
			send_dcn(T30_ERR_PAGE);
		} else if (fcf == FCF_FDM) {
			/* the receiver won't take the file as it is (T.30
			   V.5.1.3: we can't make it another) */
			DSP_DBG("t30: FDM: the file not taken\n");
			send_dcn(T30_ERR_PAGE);
		}
		break;
	case S_WAIT_CTR:
		if (fcf == FCF_CTR) {
			tries = 0;
			ppr_count = 0;
			ecm_long_train = 1;
			gap_then(RESPONSE_GAP_MS, &T30::send_ecm_burst);
		}
		break;
	default:
		break;
	}
}


/* the DIS came (or, polled, the DTC): the DCS and the pages after it;
   the host's say first */
void T30::got_dis()
{
	t1 = 0;
	if (cfg.host) {
		/* what it offers, to the host, which says how to go on */
		s16 k;
		for (k = 0; k < NRATES; k++)
			if (dis_rate_ok(dis, dis_len, &rates[k]))
				break;
		remote_bps = v34_on ? cfg.v34->rate(hdx) :
			k < NRATES ? rates[k].bps : 0;
		remote_fine = get_bit(dis, dis_len, 15);
		remote_ecm = get_bit(dis, dis_len, 27);
		remote_poll = get_bit(dis, dis_len, 9);
		host_event(T30_EV_DIS, 0);
		host_wait(T30_WAIT_DCS, &T30::host_dcs);
		return;
	}
	if (choose()) {
		send_dcn(T30_ERR_INCOMPATIBLE);
		return;
	}
	/* (the first page came before the DIS: a file it may not take) */
	if (have_page && left_out(page)) {
		page.release();
		have_page = 0;
	}
	if (!have_page && !load_next()) {
		send_dcn(files_left_out ? T30_ERR_INCOMPATIBLE :
			 T30_ERR_DOCUMENT);
		return;
	}
	if (!have_page)
		next_page_or_end();
	page_settings();
	tries = 0;
	gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
}


/*
 *    a machine paced by its host (t30_config's host)
 */

/* the host told of ev (enum t30_event), with arg */
void T30::host_event(s16 ev, s16 arg)
{
	if (cfg.host && cfg.event)
		cfg.event(cfg.ctx, ev, arg);
}

/* wait for the host (w, enum t30_wait), then f (t30_resume()); the
   call ends if it takes HOST_MS */
void T30::host_wait(enum t30_wait w, void (T30::*f)())
{
	DSP_DBG("t30: waits for the host (%d)\n", w);
	set_state(S_HOST);
	waiting = w;
	after_host = f;
	start_timer(HOST_MS);
}

/* the host's session (t30_session()) with the DIS: TSI and DCS after the
   gap */
void T30::host_dcs()
{
	if (choose()) {
		send_dcn(T30_ERR_INCOMPATIBLE);
		return;
	}
	fine = cfg.fine && get_bit(dis, dis_len, 15);
	width = fit_width(host_width);
	tries = 0;
	gap_then(RESPONSE_GAP_MS, &T30::send_dcs);
}

/* the host's next page into page: 1; 0 if it has none yet (the machine
   waits for it, then f) or no more (DCN) */
s16 T30::host_page(void (T30::*f)())
{
	s16 r = cfg.next_page ? cfg.next_page(cfg.ctx, &page) : 0;
	if (r == 1) {
		have_page = 1;
		return 1;
	}
	if (r == 2)
		host_wait(T30_WAIT_PAGE, f);
	else
		send_dcn(T30_ERR_DOCUMENT);
	return 0;
}


/*
 *    error correction mode: sending
 */

/* the page's grey levels (sRGB): its colours' luma, its black and white
   0 and 255 */
static void page_grey(const T4Page &page, std::vector<unsigned char> *grey)
{
	size_t n = static_cast<size_t>(page.width) * page.rows;
	s16 stride = T4_STRIDE(page.width);
	grey->resize(n);
	for (size_t i = 0; i < n; i++) {
		size_t y = i / page.width, x = i % page.width;
		const unsigned char *s = page.pix.data() + i * page.comps;
		(*grey)[i] = page.comps == 3 ?
			static_cast<unsigned char>((299 * s[0] + 587 * s[1] + 114 * s[2]) / 1000) :
			page.comps ? s[0] :
			(page.bits[y * stride + x / 8] >> (7 - x % 8)) & 1 ? 0 : 255;
	}
}

/* the page for T.43: in colour (mode 2) its colours as a palette, the
   most frequent first, in CIELAB; in grey its grey levels as L*; false
   when it has more than T.43 is worth (img may be null: only that) */
static bool page_t43_image(const T4Page &page, s16 mode, T43Image *img)
{
	size_t n = static_cast<size_t>(page.width) * page.rows;
	if (mode == 1) {
		std::vector<unsigned char> grey;
		page_grey(page, &grey);
		bool seen[256] = {};
		s16 levels = 0;
		for (unsigned char g : grey)
			if (!seen[g]) {
				seen[g] = true;
				if (++levels > T43_MAX_GREYS)
					return false;
			}
		if (!img)
			return true;
		img->type = T43_GREY;
		img->bits[0] = 8;
		img->width = static_cast<u32>(page.width);
		img->height = static_cast<u32>(page.rows);
		std::vector<unsigned char> l(n);
		t42_grey_to_l(grey.data(), l.data(), n);
		img->pix.assign(l.begin(), l.end());
		return true;
	}
	if (page.comps != 3)
		return false;
	std::unordered_map<u32, u32> count;
	for (size_t i = 0; i < n; i++) {
		const unsigned char *s = page.pix.data() + i * 3;
		if (++count[static_cast<u32>(s[0]) << 16 | s[1] << 8 | s[2]] == 1 &&
		    count.size() > T43_MAX_COLOURS)
			return false;
	}
	if (!img)
		return true;
	std::vector<std::pair<u32, u32>> cols(count.begin(), count.end());
	std::sort(cols.begin(), cols.end(), [](const std::pair<u32, u32> &a,
					       const std::pair<u32, u32> &b) {
		return a.second != b.second ? a.second > b.second : a.first < b.first;
	});
	if (cols.size() < 2)
		cols.push_back({0xffffff, 0});  /* (T.43: more than 2^(N-1)) */
	std::unordered_map<u32, u16> index;
	std::vector<unsigned char> rgb, lab(cols.size() * 3);
	for (size_t k = 0; k < cols.size(); k++) {
		index[cols[k].first] = static_cast<u16>(k);
		for (s16 c = 0; c < 3; c++)
			rgb.push_back(static_cast<unsigned char>(cols[k].first >> (16 - 8 * c)));
	}
	t42_rgb_to_lab(rgb.data(), lab.data(), cols.size());
	img->type = T43_PALETTE;
	img->bits[0] = 1;
	while ((static_cast<size_t>(1) << img->bits[0]) < cols.size())
		img->bits[0]++;
	img->width = static_cast<u32>(page.width);
	img->height = static_cast<u32>(page.rows);
	img->palette.assign(lab.begin(), lab.end());
	img->pix.resize(n);
	for (size_t i = 0; i < n; i++) {
		const unsigned char *s = page.pix.data() + i * 3;
		img->pix[i] = index[static_cast<u32>(s[0]) << 16 | s[1] << 8 | s[2]];
	}
	return true;
}

static void page_t44_image(const T4Page &page, s16 mode, T44Image *img);

/* t30_config's mrc_jbig2 bits are T44Options' jbig2 bits */
static_assert(T30_JBIG2_MATCH == T44_JBIG2_MATCH && T30_JBIG2_REFINE == T44_JBIG2_REFINE &&
	      T30_JBIG2_HALFTONE == T44_JBIG2_HALFTONE, "T30_JBIG2_* and T44_JBIG2_*");

/* the page coded (MH, no fill: ECM has no minimum row time), its bits
   packed into octets in the order they go out, the first in the lowest
   bit (T.4 A.3.6.2), then the first block */
void T30::start_ecm_page()
{
	size_t k;
	if (cfg.host && !have_page && !host_page(&T30::start_ecm_page))
		return;
	page_bits.release();
	if (bft) {
		/* T.434: the BINARY-DATA message as it is */
		ecm_doc = page.file;
	} else if (mrc) {
		/* T.44: the mask in T.85 if the remote has it, else MH;
		   the image layers in YCC if we ask for it and the
		   remote takes it (bit 119) */
		T44Image img;
		T44Options o;
		page_t44_image(page, mrc, &img);
		o.mask_coder = get_bit(dis, dis_len, 78) ? T44_MASK_JBIG : T44_MASK_MH;
		o.mode = mrc_mode;
		o.ycc = mrc_ycc != 0;
		o.bw = mrc == 3;
		o.shared_id = static_cast<u32>(pages + 1);
		o.jbig2 = static_cast<u32>(cfg.mrc_jbig2) &
			(T44_JBIG2_MATCH | T44_JBIG2_REFINE | T44_JBIG2_HALFTONE);
		t44_encode(img, o, &ecm_doc);
	} else if (jpeg) {
		/* T.42: the page's colour (or grey, or its black and
		   white) in CIELAB, the JPEG's octets as they are */
		JpegImage img;
		size_t n = static_cast<size_t>(page.width) * page.rows;
		img.width = static_cast<u32>(page.width);
		img.height = static_cast<u32>(page.rows);
		img.comps = jpeg == 2 ? 3 : 1;
		JpegOptions o;
		if (jpeg_ycc || jpeg_bits == 12) {
			/* sYCC (T.4 Annex I: no G3FAX segments) or 12
			   bits: the samples of that colour */
			std::vector<unsigned char> grey;
			img.colour.space = jpeg_ycc ? T42_YCC : T42_CIELAB;
			img.colour.illuminant = jpeg_ycc ? T42_D65 : T42_D50;
			img.colour.bits = jpeg_bits;
			if (img.comps == 1)
				page_grey(page, &grey);
			t42_image_from_rgb(&img, img.comps == 1 ? grey.data() : page.pix.data());
			if (jpeg_ycc)
				o.dpi = 0;
		} else {
			img.pix.resize(n * img.comps);
			if (jpeg == 2) {
				t42_rgb_to_lab(page.pix.data(), img.pix.data(), n);
			} else {
				std::vector<unsigned char> grey;
				page_grey(page, &grey);
				t42_grey_to_l(grey.data(), img.pix.data(), n);
			}
		}
		jpeg_encode(img, o, &ecm_doc);
	} else if (t43) {
		/* T.43: the page lossless, its octets as they are */
		T43Image img;
		page_t43_image(page, t43, &img);
		t43_encode(img, T43Options(), &ecm_doc);
	} else if (t85) {
		/* T.85: the BIE's octets as they are (its bit order the
		   frames') */
		jbig_encode(&page, JbigOptions(), &ecm_doc);
	} else {
		/* MMR, MR or MH */
		if (mmr)
			page.encode_mmr(&page_bits, unc);
		else if (mr)
			page.encode_mr(&page_bits, fine ? 4 : 2, 0, 0, 1, unc);
		else
			page.encode_mh(&page_bits, 0, 0, 1);
		ecm_doc.assign((page_bits.n + 7) / 8, 0);
		for (k = 0; k < page_bits.n; k++)
			if (t4_bits_get(&page_bits, k))
				ecm_doc[k / 8] |= 1 << (k % 8);
		page_bits.release();
	}
	ecm_doc_pos = 0;
	ecm_block = 0;
	DSP_DBG("t30: page %d: %" PRId32 " rows, %zu octets in ECM (%s)\n",
		pages + 1, page.rows, ecm_doc.size(), coding_name());
	start_ecm_block();
}

/* the next block of the page from ecm_doc_pos: up to 256 frames, all
   of them to send */
void T30::start_ecm_block()
{
	size_t left = ecm_doc.size() - ecm_doc_pos;
	size_t n = (left + ecm_size - 1) / ecm_size;
	if (n == 0)
		n = 1;
	if (n > ECM_FRAMES)
		n = ECM_FRAMES;
	ecm_frames = static_cast<s16>(n);
	ecm_last = ecm_doc_pos + n * ecm_size >= ecm_doc.size();
	zero(ecm_send);
	for (s16 k = 0; k < ecm_frames; k++)
		ecm_send[k / 8] |= 1 << (k % 8);
	ppr_count = 0;
	rnr_count = 0;
	ecm_eor = 0;
	send_ecm_burst();
}

/* the HDLC transmitter's next ECM frame into buf (its FCS and flags are
   the transmitter's): an FCD still to send, else RCP three times (T.4
   A.1); -1 after them */
s16 T30::hdlc_tx_next(HdlcEcm, unsigned char *buf, s16 /* max */)
{
	while (etx_frame < ecm_frames &&
	       !(ecm_send[etx_frame / 8] >> (etx_frame % 8) & 1))
		etx_frame++;
	if (etx_frame < ecm_frames) {
		size_t at =
			ecm_doc_pos + static_cast<size_t>(etx_frame) * ecm_size;
		size_t n = at < ecm_doc.size() ? ecm_doc.size() - at : 0;
		if (n > static_cast<size_t>(ecm_size))
			n = ecm_size;
		buf[0] = HDLC_ADDR;
		buf[1] = HDLC_CTRL;
		buf[2] = FCF_FCD;
		buf[3] = static_cast<unsigned char>(etx_frame);
		/* the last frame padded to the size, as most receivers
		   expect; a file's short (T.4 B.6: no pad octets) */
		memset(buf + 4, 0, ecm_size);
		if (n)
			memcpy(buf + 4, &ecm_doc[at], n);
		etx_frame++;
		return static_cast<s16>(4 + (bft && n ? n : ecm_size));
	}
	if (etx_rcp < 3) {
		buf[0] = HDLC_ADDR;
		buf[1] = HDLC_CTRL;
		buf[2] = FCF_RCP;
		etx_rcp++;
		return 3;
	}
	return -1;
}

/* the frames of ecm_send, on the page's modulation (V.17: the short
   training, but after CTC) */
void T30::send_ecm_burst()
{
	s16 v17 = rates[rate].family == 2;
	etx_frame = etx_rcp = 0;
	if (v34_on) {
		/* on the primary channel: we must be its source */
		if (!cfg.v34->source(hdx)) {
			DSP_DBG("t30: V.34: the remote sends the primary "
				"channel\n");
			send_dcn(T30_ERR_INCOMPATIBLE);
			return;
		}
		EcmTx::hdlc_tx_start(8 * 8, 3 * 8);
		pri_end = 0;
		cfg.v34->primary(hdx);
		ecm_long_train = 0;
		set_state(S_ECM_TX);
		DSP_DBG("t30: ECM page %d block %d: %d frames%s (V.34)\n",
			ecm_page, ecm_block, ecm_frames,
			ppr_count ? " (again)" : "");
		return;
	}
	if (cfg.t38) {
		t38_start(T38_TX_ECM);
	} else {
		/* 200 ms of flags and one more first, three after the last
		   frame */
		EcmTx::hdlc_tx_start(rates[rate].bps / 5 / 8 * 8 + 8, 3 * 8);
		tx.init(rates[rate].mod, v17 && !ecm_long_train, srate,
			EcmTx::hdlc_tx_cb, this);
	}
	ecm_long_train = 0;
	tx_on = 1;
	set_state(S_ECM_TX);
	DSP_DBG("t30: ECM page %d block %d: %d frames%s\n", ecm_page,
		ecm_block, ecm_frames, ppr_count ? " (again)" : "");
}

/* the post-message command of PPS and EOR: the page's (with PRI-Q for
   the host's interrupt) at its last block, else NULL */
s16 T30::block_command() const
{
	if (!ecm_last)
		return FCF_NULL;
	return (pri_sent ? pri_of(last_post) : last_post) | x_bit;
}

/* PPS: the command after the block, the page and block counters, the
   frames in the block less one (T.30 A.4.3) */
void T30::send_pps()
{
	unsigned char fif[4];
	if (ecm_last) {
		s16 c = post_command();
		if (c < 0) {
			host_wait(T30_WAIT_POST, &T30::send_pps);
			return;
		}
		last_post = c;
		/* the host's interrupt: PPS-PRI-Q, at the end of the page
		   only (T.30 A.6.1) */
		if (pri_req) {
			pri_sent = 1;
			pri_req = 0;
		}
	}
	fif[0] = static_cast<unsigned char>(block_command());
	fif[1] = static_cast<unsigned char>(ecm_page);
	fif[2] = static_cast<unsigned char>(ecm_block);
	fif[3] = static_cast<unsigned char>(ecm_frames - 1);
	new_frames();
	add_frame(FCF_PPS, fif, 4);
	send_frames(S_WAIT_PPS_RESP);
}

/* continue to correct at the rate now (DCS bits 11-14): the frames
   still missing after CTR, the first burst with the long training */
void T30::send_ctc()
{
	unsigned char fif[2];
	fif[0] = 0;
	fif[1] = static_cast<unsigned char>(rates[rate].bits << 2);
	new_frames();
	add_frame(FCF_CTC, fif, 2);
	send_frames(S_WAIT_CTR);
}

/* EOR: the end of retransmission, the block's frames still missing
   given up; with the PPS's command (T.30 Annex A).  ERR to come, as
   MCF to the PPS */
void T30::send_eor()
{
	unsigned char fif[1];
	fif[0] = static_cast<unsigned char>(block_command());
	DSP_DBG("t30: EOR for block %d\n", ecm_block);
	ecm_eor = 1;
	new_frames();
	add_frame(FCF_EOR, fif, 1);
	send_frames(S_WAIT_PPS_RESP);
}

/* RR: is the receiver ready now (after its RNR) */
void T30::send_rr()
{
	new_frames();
	add_frame(FCF_RR, nullptr, 0);
	send_frames(S_WAIT_PPS_RESP);
}


/*
 *    error correction mode: receiving
 */

/* a block of ECM frames coming on the fast modulation (V.17: the short
   training, but after CTC) */
void T30::start_ecm_rx()
{
	s16 v17 = rates[rate].family == 2;
	EcmRx::hdlc_rx_reset();
	ecm_rcp = 0;
	start_fast(v17 && !ecm_long_train);
	ecm_long_train = 0;
	set_state(S_RX_ECM);
	start_timer(T2_MS * 2);
}

/* the block's carrier went (or RCP came): the command follows on V.21 */
void T30::ecm_block_end()
{
	stop_fast();
	set_state(S_WAIT_PPS);
	start_timer(T2_MS);
}

/* a frame off the fast modulation, FCS checked; an FCD frame is kept
   only when the session has the block's buffer */
void T30::ecm_frame_in(const unsigned char *d, s16 len)
{
	if (d[0] != HDLC_ADDR || len < 3)
		return;
	if ((d[2] & 0xfe) == FCF_FCD && len >= 5) {
		s16 fn = d[3], n = len - 4;
		/* (no buffer: not a page we receive in ECM) */
		if (ecm_rx.empty())
			return;
		/* (longer than the DCS said: broken, as below) */
		if (n > ecm_size) {
			DSP_DBG("t30: ECM frame %d of %d octets\n", fn, n);
			return;
		}
		memcpy(&ecm_rx[static_cast<size_t>(fn) * ECM_SIZE], d + 4, n);
		ecm_rx_len[fn] = static_cast<s16>(n);
	} else if ((d[2] & 0xfe) == FCF_RCP) {
		if (!ecm_rcp++)
			DSP_DBG("t30: RCP\n");
	}
}

/* a flag from the ECM HDLC receiver: the frame before it, if whole
   octets with a good FCS */
void T30::hdlc_rx_frame(HdlcEcm, const unsigned char *d, s16 len,
			bool whole)
{
	if (whole && len >= 5 && hdlc_fcs(d, len) == HDLC_FCS_GOOD)
		ecm_frame_in(d, len - 2);
}

/* a response to the sender, remembered for its RR */
void T30::ecm_respond(s16 fcf, const unsigned char *fif, s16 len,
		      enum state next_)
{
	/* (test: busy, always) */
	if (rnr_test && (fcf == FCF_MCF || fcf == FCF_PPR ||
			 fcf == FCF_RNR)) {
		fcf = FCF_RNR;
		len = 0;
		next_ = S_WAIT_PPS;
	}
	last_resp = fcf;
	last_resp_len = len;
	if (len)
		memcpy(last_resp_fif, fif, len);
	last_resp_next = next_;
	new_frames();
	add_frame(fcf, fif, len);
	send_frames(next_);
}

/* the page is complete (PPS or EOR with MPS, EOP, EOM): to the page's
   receiver; the state after our answer.  pri: a PRI-Q that the host
   answers (T30_EV_POST 3 to 5) */
enum state T30::ecm_page_end(s16 fcf2, bool pri)
{
	T4Page *p = &rx_page;
	bool came = false;
	if (rx_page_on && bft) {
		page_ok = bft_page();
		came = page_ok;
		t4rx.release();
		p->release();
		rx_page_on = 0;
	} else if (rx_page_on) {
		if (mrc)
			mrc_page();
		else if (jpeg)
			jpeg_page();
		else if (t43)
			t43_page();
		else if (t85)
			jbig_page();
		else if (mmr)
			mmr_page();
		else
			t4rx.end();
		page_ok = p->rows > 0 && p->bad_rows * 20 < p->rows;
		came = page_ok;
		DSP_DBG("t30: ECM page of %" PRId32 " rows, %" PRId32
			" bad: %s\n", p->rows, p->bad_rows,
			page_ok ? "ok" : "bad");
		if (page_ok) {
			pages++;
			if (cfg.page_received)
				cfg.page_received(cfg.ctx, p);
		}
		t4rx.release();
		p->release();
		rx_page_on = 0;
	}
	ecm_page++;
	/* (a repeated PPS for the page's last block, after our MCF got
	   lost, is page - 1, block 0: see got_pps()) */
	ecm_block = 0;
	if (came)
		host_event(T30_EV_POST,
			   (fcf2 == FCF_MPS || fcf2 == FCF_PRI_MPS ? 0 :
			    fcf2 == FCF_EOM || fcf2 == FCF_PRI_EOM ? 1 : 2) + (pri ? 3 : 0));
	if (fcf2 == FCF_MPS || fcf2 == FCF_PRI_MPS)
		return S_RX_PAGE;
	/* EOP or EOM: the end of the document, and of its global T.44
	   shared data (B.4) */
	mrc_shared.clear();
	if (fcf2 == FCF_EOP || fcf2 == FCF_PRI_EOP) {
		eop_acked = 1;
		return S_WAIT_DCN;
	}
	return S_CED;                   /* EOM: phase B again */
}

/* T.85: the page's BIE into rx_page (T4_WIDTH wide; one that does not
   decode whole has its rows so far, and 1 of them bad) */
void T30::jbig_page()
{
	T4Page jp;
	jp.fine = fine;
	s16 r = jbig_decode(doc_rx.data(), doc_rx.size(), T85_MAX_ROWS, &jp);
	DSP_DBG("t30: T.85 page of %zu octets: %d by %" PRId32 " %s\n",
		doc_rx.size(), jp.width, jp.rows,
		r == 0 ? "" : r > 0 ? "(cut short)" : "(no T.85 header)");
	rx_page.release();
	rx_page.init(width, fine);
	if (r >= 0)
		rx_page.fit(&jp, 1);
	if (r)
		rx_page.bad_rows = rx_page.rows ? 1 : 0;
	jp.release();
	doc_rx.clear();
}

/* T.6: the page's MMR (its octets the first bit lowest, T.4 A.3.6.2)
   into rx_page; data that ends before EOFB, or a code that is no code,
   ends the page there */
void T30::mmr_page()
{
	rx_page.release();
	rx_page.init(width, fine);
	rx_page.decode(doc_rx.data(), doc_rx.size(), 4, 0, 0, T85_MAX_ROWS);
	DSP_DBG("t30: MMR page of %zu octets: %" PRId32 " rows\n",
		doc_rx.size(), rx_page.rows);
	doc_rx.clear();
}

/* T.42: the page's JPEG into rx_page, in colour or grey (sRGB) and
   dithered, T4_WIDTH wide (as jbig_page()) */
void T30::jpeg_page()
{
	JpegImage img;
	s16 r = jpeg_decode(doc_rx.data(), doc_rx.size(), T85_MAX_ROWS, &img);
	DSP_DBG("t30: JPEG page of %zu octets: %u by %u, %d components %s\n",
		doc_rx.size(), img.width, img.height, img.comps,
		r == 0 ? "" : r > 0 ? "(cut short)" : "(no JPEG)");
	rx_page.release();
	rx_page.init(T4_WIDTH, 1);
	if (r >= 0 && img.width && img.height) {
		/* its colour: the bits, gamut and illuminant of the JPEG
		   (DIS bits 71, 74 and 75), the space from the DCS (bit
		   127: sYCC, D65) */
		std::vector<unsigned char> s;
		if (jpeg_ycc) {
			img.colour.space = T42_YCC;
			img.colour.illuminant = T42_D65;
		}
		if (t42_image_to_rgb(img, &s))
			rx_page.set_pix(s.data(), img.comps, img.width, img.height);
		else
			r = -1;
	}
	if (r)
		rx_page.bad_rows = rx_page.rows ? 1 : 0;
	doc_rx.clear();
}

/* T.43: the page's BCIE into rx_page (as jpeg_page()) */
void T30::t43_page()
{
	T43Image img;
	s16 r = t43_decode(doc_rx.data(), doc_rx.size(), T43_MAX_ROWS, &img);
	DSP_DBG("t30: T.43 page of %zu octets: %u by %u, type %d %s\n",
		doc_rx.size(), img.width, img.height, img.type,
		r == 0 ? "" : r > 0 ? "(cut short)" : "(no T.43)");
	rx_page.release();
	rx_page.init(T4_WIDTH, 1);
	if (r >= 0 && img.width && img.height) {
		std::vector<unsigned char> s;
		s16 comps;
		t43_to_srgb(img, &s, &comps);
		rx_page.set_pix(s.data(), comps, img.width, img.height);
	}
	if (r)
		rx_page.bad_rows = rx_page.rows ? 1 : 0;
	doc_rx.clear();
}

/* T.44: the page's MRC into rx_page (as jpeg_page()) */
void T30::mrc_page()
{
	T44Image img;
	s16 r = t44_decode(doc_rx.data(), doc_rx.size(), T43_MAX_ROWS, &img, mrc == 3, &mrc_shared);
	DSP_DBG("t30: T.44 page of %zu octets: %u by %u, %d components %s\n",
		doc_rx.size(), img.width, img.height, img.comps,
		r == 0 ? "" : r > 0 ? "(cut short)" : "(no MRC)");
	rx_page.release();
	rx_page.init(T4_WIDTH, 1);
	if (r >= 0 && img.width && img.height) {
		rx_page.set_pix(img.pix.data(), img.comps, img.width, img.height);
		if (mrc == 3) {
			/* MRCbw: a black and white page (its rows, from
			   the 0 and 255 of t44_decode) */
			rx_page.comps = 0;
			rx_page.pix.clear();
		}
	}
	if (r)
		rx_page.bad_rows = rx_page.rows ? 1 : 0;
	doc_rx.clear();
}

/* T.434: the page's octets after the files' so far; each BINARY-DATA
   message whole to the receiver (a file may take pages, a page hold
   files: T.30 V.4).  False when they are none */
bool T30::bft_page()
{
	bft_rx.insert(bft_rx.end(), doc_rx.begin(), doc_rx.end());
	doc_rx.clear();
	size_t pos = 0;
	bool ok = true;
	while (pos < bft_rx.size()) {
		long n = t434_length(bft_rx.data() + pos, bft_rx.size() - pos);
		if (n == 0)
			break;          /* (the rest on the next page) */
		if (n < 0) {
			DSP_DBG("t30: %zu octets of no binary file\n",
				bft_rx.size() - pos);
			pos = bft_rx.size();
			ok = false;
			break;
		}
		T4Page f;
		f.file.assign(bft_rx.begin() + static_cast<long>(pos),
			      bft_rx.begin() + static_cast<long>(pos) + n);
		DSP_DBG("t30: a binary file's message of %ld octets\n", n);
		files++;
		if (cfg.page_received)
			cfg.page_received(cfg.ctx, &f);
		f.release();
		pos += static_cast<size_t>(n);
	}
	bft_rx.erase(bft_rx.begin(), bft_rx.begin() + static_cast<long>(pos));
	return ok;
}

/* how a page would go: 2 in colour JPEG, 1 in grey JPEG (the remote
   without colour), 0 not in JPEG (it has no colour, or the remote no
   JPEG) */
s16 T30::page_jpeg(const T4Page &p) const
{
	if (!p.comps || !ecm_on || cfg.no_colour || cfg.host ||
	    !get_bit(dis, dis_len, 68) || !get_bit(dis, dis_len, 15) ||
	    page_t43(p) || page_mrc(p))
		return 0;
	return p.comps == 3 && get_bit(dis, dis_len, 69) ? 2 : 1;
}

/* the page as a T.44 image: its colour (or, mode 1, grey) at 200 pels
   an inch; a black and white page (MRCbw) as 0 and 255, each row two
   times at standard resolution */
static void page_t44_image(const T4Page &page, s16 mode, T44Image *img)
{
	img->width = static_cast<u32>(page.width);
	img->height = static_cast<u32>(page.rows);
	img->dpi = 200;
	if (mode == 2 && page.comps == 3) {
		img->comps = 3;
		img->pix = page.pix;
	} else {
		img->comps = 1;
		page_grey(page, &img->pix);
	}
	if (!page.comps && !page.fine) {
		const size_t w = img->width;
		std::vector<unsigned char> two(img->pix.size() * 2);
		for (size_t y = 0; y < img->height; y++)
			for (s16 k = 0; k < 2; k++)
				memcpy(&two[(y * 2 + k) * w], &img->pix[y * w], w);
		img->pix.swap(two);
		img->height *= 2;
	}
}

/* how a page would go in T.44 instead (its text sharp in the mask, the
   rest in JPEG): 2 in colour, 1 in grey (a grey page, or the remote
   without colour), 0 not (the remote has no T.44 mode 1, or the page
   no text: JPEG, if any; one of few colours goes in T.43) */
s16 T30::page_mrc(const T4Page &p) const
{
	if (!p.comps)
		return ecm_on && cfg.mrcbw && !cfg.no_mrc && !cfg.host && p.file.empty() &&
			p.rows && get_bit(dis, dis_len, 15) && dis_mrcbw_mode() ? 3 : 0;
	if (!ecm_on || cfg.no_colour || cfg.no_mrc || cfg.host ||
	    !get_bit(dis, dis_len, 68) || !get_bit(dis, dis_len, 15) ||
	    !(get_bit(dis, dis_len, 92) | get_bit(dis, dis_len, 93) |
	      get_bit(dis, dis_len, 94)) || page_t43(p))
		return 0;
	s16 mode = p.comps == 3 && get_bit(dis, dis_len, 69) ? 2 : 1;
	u32 sum = 2166136261u;
	for (size_t i = 0; i < p.pix.size(); i += 61)
		sum = (sum ^ p.pix[i]) * 16777619u;
	if (p.pix.data() != worth_pix || p.pix.size() != worth_len || sum != worth_sum ||
	    mode != worth_mode) {
		T44Image img;
		page_t44_image(p, mode, &img);
		worth = t44_worth(img);
		worth_pix = p.pix.data();
		worth_len = p.pix.size();
		worth_sum = sum;
		worth_mode = mode;
	}
	return worth ? mode : 0;
}

/* the highest T.44 mode that we offer and send in: cfg.mrc_max, 1 to 4
   (0, or more than 4: 4) */
s16 T30::mrc_max() const
{
	return cfg.mrc_max >= 1 && cfg.mrc_max < 4 ? cfg.mrc_max : 4;
}

/* the T.44 mode that we send in, from the remote's DIS and mrc_max():
   0 none, 1 or 2 (as offered), 3 (it offers mode 3 or more, but not
   what our mode 4 uses), or 4 (it also offers T.45, SharedDataMemory
   and T.89 profile 2) */
s16 T30::dis_mrc_mode() const
{
	s16 m = get_bit(dis, dis_len, 92) | get_bit(dis, dis_len, 93) << 1 |
		get_bit(dis, dis_len, 94) << 2;
	if (m > mrc_max())
		m = mrc_max();
	if (m <= 1)
		return m;
	/* bits 124-126 (bit 126 the LSB): 2 profile 2, 4 profiles 2
	   and 3 */
	s16 prof = get_bit(dis, dis_len, 124) << 2 |
		get_bit(dis, dis_len, 125) << 1 | get_bit(dis, dis_len, 126);
	if (m >= 4 && get_bit(dis, dis_len, 116) &&
	    (get_bit(dis, dis_len, 117) | get_bit(dis, dis_len, 118)) &&
	    (prof == 2 || prof == 4))
		return 4;
	return m < 3 ? m : 3;
}

/* the T.44 mode that we send black and white pages in (MRCbw, T.4
   H.5.5): 0 when the remote has no DIS bit 115, else its mode as
   mrc_max() permits, 4 only with a SharedDataMemory level and T.89
   profile 2 (no T.45: no image layers), else 3 at most */
s16 T30::dis_mrcbw_mode() const
{
	if (!get_bit(dis, dis_len, 115))
		return 0;
	s16 m = get_bit(dis, dis_len, 92) | get_bit(dis, dis_len, 93) << 1 |
		get_bit(dis, dis_len, 94) << 2;
	if (m > mrc_max())
		m = mrc_max();
	if (m <= 1)
		return m;
	s16 prof = get_bit(dis, dis_len, 124) << 2 |
		get_bit(dis, dis_len, 125) << 1 | get_bit(dis, dis_len, 126);
	if (m >= 4 && (get_bit(dis, dis_len, 117) | get_bit(dis, dis_len, 118)) &&
	    (prof == 2 || prof == 4))
		return 4;
	return m < 3 ? m : 3;
}

/* a binary file that goes: 1 with ECM and the remote's BFT */
s16 T30::page_bft(const T4Page &p) const
{
	return !p.file.empty() && ecm_on && cfg.bft && !cfg.host &&
		get_bit(dis, dis_len, 53);
}

/* how a page would go in T.43 instead (lossless, and smaller for few
   colours): 2 in colour, a palette of at most T43_MAX_COLOURS; 1 in
   grey, at most T43_MAX_GREYS levels (a grey page, or the remote
   without colour); 0 not (JPEG, if any) */
s16 T30::page_t43(const T4Page &p) const
{
	if (!p.comps || !ecm_on || cfg.no_colour || cfg.no_t43 || cfg.host ||
	    !get_bit(dis, dis_len, 68) || !get_bit(dis, dis_len, 36) ||
	    !get_bit(dis, dis_len, 15))
		return 0;
	if (p.comps == 3 && get_bit(dis, dis_len, 69))
		return page_t43_image(p, 2, nullptr) ? 2 : 0;
	return page_t43_image(p, 1, nullptr) ? 1 : 0;
}

/* the block's frames into the page (last: it ends the page); true if
   they decode without errors, or would not by asking again.  ECM's
   frames came with good FCSs, so a row with errors is data lost on the
   way: on T.38 a packet lost before Asterisk's UDPTL (which numbers them
   anew), the gateway's FCS_OK, and none to check.  Then the page is as
   it was, and *map has the frame the bad row ended in and the one
   before it, for PPR (a few times at most for a block: the sender's own
   data may be wrong) */
bool T30::ecm_block_decodes(bool last, unsigned char *map)
{
	s16 k, bad = -1;
	if (t85 || jpeg || t43 || mrc || bft || mmr) {
		/* the BIE, JPEG, BCIE or MRC is decoded at the end of the page
		   (a file's octets taken); its frames came with good FCSs */
		for (k = 0; k < ecm_rx_frames; k++)
			doc_rx.insert(doc_rx.end(),
				       &ecm_rx[static_cast<size_t>(k) * ECM_SIZE],
				       &ecm_rx[static_cast<size_t>(k) * ECM_SIZE] +
				       ecm_rx_len[k]);
		return true;
	}
	T4Page page = rx_page;
	T4Rx rx = t4rx;

	rx.page = &page;
	for (k = 0; k < ecm_rx_frames && !rx.done; k++) {
		const unsigned char *d =
			&ecm_rx[static_cast<size_t>(k) * ECM_SIZE];
		for (s32 i = 0; i < ecm_rx_len[k] * 8 && !rx.done; i++) {
			rx.bit(d[i / 8] >> (i % 8) & 1);
			if (bad < 0 && page.bad_rows > rx_page.bad_rows)
				bad = k;
		}
	}
	if (bad < 0 && last && !rx.done) {
		/* (its last row too: the end() of ecm_page_end()) */
		T4Page end_page = page;
		T4Rx end_rx = rx;
		end_rx.page = &end_page;
		end_rx.end();
		if (end_page.bad_rows > rx_page.bad_rows)
			bad = static_cast<s16>(ecm_rx_frames - 1);
	}
	if (bad >= 0 && ecm_rx_redo < TRIES) {
		DSP_DBG("t30: ECM block: a bad row in frame %d: PPR\n", bad);
		ecm_rx_redo++;
		memset(map, 0, 32);
		for (k = bad > 0 ? bad - 1 : 0; k <= bad; k++) {
			ecm_rx_len[k] = -1;
			map[k / 8] |= 1 << (k % 8);
		}
		return false;
	}
	rx_page = std::move(page);
	t4rx = rx;
	t4rx.page = &rx_page;
	return true;
}

/* a PPS (T.30 A.4.3): PPR with the map of the frames missing, else MCF
   and the block into the page, which ends if the PPS says so */
void T30::got_pps(const unsigned char *fif, s16 len)
{
	unsigned char map[32];
	s16 fcf2, page_no, block, n, k, missing = 0;

	if (len < 4) {
		DSP_DBG("t30: PPS of %d octets\n", len);
		return;
	}
	fcf2 = fif[0] & 0xfe;
	page_no = fif[1];
	block = fif[2];
	n = fif[3] + 1;
	DSP_DBG("t30: PPS %02x page %d block %d, %d frames\n", fcf2, page_no,
		block, n);
	if (pri_sent && is_pri(fcf2) && (last_resp == FCF_PIP || last_resp == FCF_PIN)) {
		/* our PIP or PIN, and its PPS-PRI-Q: it takes the
		   interrupt (T.30 A.6.2) */
		pri_sent = 0;
		interrupt = last_resp == FCF_PIP ? 1 : 2;
		stop_fast();
		suspend();
		return;
	}
	if (page_no != (ecm_page & 0xff) || block != (ecm_block & 0xff)) {
		/* the sender missed our MCF (or PIP) to the last block:
		   again */
		if ((last_resp == FCF_MCF || last_resp == FCF_PIP) &&
		    ((page_no == (ecm_page & 0xff) &&
		      block == ((ecm_block - 1) & 0xff)) ||
		     (page_no == ((ecm_page - 1) & 0xff) && ecm_block == 0))) {
			ecm_respond(last_resp, nullptr, 0, last_resp_next);
			return;
		}
		DSP_DBG("t30: PPS for page %d block %d, not %d/%d\n",
			page_no, block, ecm_page & 0xff, ecm_block & 0xff);
		send_dcn(T30_ERR_PAGE);
		return;
	}
	/* the frame count: the block's on its first PPS, maybe only the
	   burst's on the later ones */
	if (n > ecm_rx_frames)
		ecm_rx_frames = n;
	/* (test: frame 0 never comes) */
	if (ppr_test)
		ecm_rx_len[0] = -1;
	zero(map);
	for (k = 0; k < ecm_rx_frames; k++) {
		/* a frame of the block is the DCS's size, but for the last
		   one of the page's last block, which may be short: one that
		   isn't lost some of its data on the way (on T.38 a packet
		   lost before Asterisk's UDPTL, which numbers them anew: the
		   FCS_OK of the gateway in front of it, none to check) */
		if (ecm_rx_len[k] >= 0 && ecm_rx_len[k] != ecm_size &&
		    (k < ecm_rx_frames - 1 || fcf2 == FCF_NULL)) {
			DSP_DBG("t30: ECM frame %d of %d octets, not %d\n", k,
				ecm_rx_len[k], ecm_size);
			ecm_rx_len[k] = -1;
		}
		if (ecm_rx_len[k] < 0) {
			map[k / 8] |= 1 << (k % 8);
			missing++;
		}
	}
	if (missing) {
		DSP_DBG("t30: %d of %d frames missing: PPR\n", missing,
			ecm_rx_frames);
		ecm_respond(FCF_PPR, map, 32, S_RX_ECM);
		return;
	}
	/* the block to the page, bit by bit as on the line */
	if (rx_page_on && !ecm_block_decodes(fcf2 != FCF_NULL, map)) {
		ecm_respond(FCF_PPR, map, 32, S_RX_ECM);
		return;
	}
	for (k = 0; k < ECM_FRAMES; k++)
		ecm_rx_len[k] = -1;
	ecm_rx_frames = -1;
	ecm_rx_redo = 0;
	ecm_block++;
	if (fcf2 == FCF_NULL) {
		ecm_respond(FCF_MCF, nullptr, 0, S_RX_ECM);
		return;
	}
	/* the frames came without errors: MCF, whatever the page; for
	   a PPS-PRI-Q the host (the operator) says first, T3 at most
	   (Figure 5-2p); the host's own interrupt: PIP */
	const bool pri = is_pri(fcf2) && cfg.interrupts;
	enum state next_ = ecm_page_end(fcf2, pri);
	if (pri || (cfg.hold_post && page_ok)) {
		pri_fcf = fcf2;
		pri_next = next_;
		host_wait(T30_WAIT_RESPONSE, &T30::ecm_pri_response);
		start_timer(T3_MS);
		return;
	}
	ecm_post_respond(fcf2, next_, pri_req != 0);
}

/* the host's answer to a PPS-PRI-Q (or T3 went by): PIP if it asked
   for the interrupt, else MCF */
void T30::ecm_pri_response()
{
	ecm_post_respond(pri_fcf, pri_next, pri_req != 0);
}

/* our response to the page's last PPS (its fcf2) with ECM: pri, PIP
   (PIN for a page that did not decode): after a PPS-PRI-Q the
   interrupt, else the sender's PPS-PRI-Q may follow (T.30 A.6.2); else
   MCF; then next_ */
void T30::ecm_post_respond(s16 fcf2, enum state next_, bool pri)
{
	pri_req = 0;
	pri_sent = 0;
	if (!pri) {
		ecm_respond(FCF_MCF, nullptr, 0, next_);
		return;
	}
	const s16 resp = page_ok && !pri_pin ? FCF_PIP : FCF_PIN;
	page_ok = 0;
	if (is_pri(fcf2)) {
		interrupt = resp == FCF_PIP ? 1 : 2;
		ecm_respond(resp, nullptr, 0, S_PRI);
		return;
	}
	pri_sent = 1;
	/* (EOM: its PPS-PRI-EOM, or our DIS after T4) */
	ecm_respond(resp, nullptr, 0, next_ == S_CED ? S_WAIT_DCS : next_);
}


/*
 *    the V.21 receiver: HDLC frames into messages
 */

/* a flag from the V.21 HDLC receiver: the frame before it into msg[]
   if whole octets (address, control, FCF and FCS at least) with a good
   FCS; the final bit makes the message ready */
void T30::hdlc_rx_frame(HdlcV21, const unsigned char *d, s16 len,
			bool whole)
{
	if (!whole || len < 5)
		return;
	if (nmsg >= MAX_FRAMES * 2)
		return;
	if (hdlc_fcs(d, len) != HDLC_FCS_GOOD || d[0] != HDLC_ADDR) {
		DSP_DBG("t30: frame of %d bytes with a bad FCS\n", len);
		return;
	}
	memcpy(msg[nmsg], d, len);
	msg_len[nmsg++] = len - 2;
	if (d[1] & HDLC_FINAL)
		msg_ready = 1;
}

/* a fresh V.21 receiver, no message pending */
void T30::restart_v21()
{
	if (!cfg.t38)
		v21.init(FM_V21, 0, srate, V21Rx::hdlc_rx_cb, this, nullptr);
	V21Rx::hdlc_rx_reset();
	nmsg = 0;
	msg_ready = 0;
	t38_hdlc_len = 0;
	t38_hdlc_lost = 0;
}


/*
 *    T.38: IFP packets instead of the modulations
 */

/* the transmission of kind on its way (its packets by t38_tx_sample()):
   kind's indicator and training; V.17 pages and ECM blocks with the
   short one (but after CTC), the TCF with the long one */
void T30::t38_start(s16 kind)
{
	t38_kind = kind;
	t38_step = T38_STEP_SILENCE;
	t38_wait = -1;
	t38_acc = 0;
	t38_due = 0;
	t38_debt = 0;
	t38_long_train = kind == T38_TX_TCF ||
		(kind == T38_TX_ECM && ecm_long_train);
	t38_frame_len = t38_next_len = -1;
	t38_frame_pos = 0;
	t38_t4_pos = 0;
	t38_t4_len = kind == T38_TX_TCF ? static_cast<size_t>(tcf_bits) / 8 :
		kind == T38_TX_PAGE ? (page_bits.n + 7) / 8 : 0;
}

/* an indicator, unless it is the last one sent (none while the
   transmission is lost for a test) */
void T30::t38_ind(s16 ind)
{
	struct t38_ifp p;
	if (ind == t38_last_ind)
		return;
	t38_last_ind = ind;
	zero(p);
	p.type = ind;
	if (!tx_mute && cfg.t38_tx)
		cfg.t38_tx(cfg.ctx, &p);
}

/* a data packet of the transmission's modulation: n octets as field
   type (none if n is 0), then end, a field without data (-1: none) */
void T30::t38_data(s16 type, const unsigned char *d, s16 n, s16 end)
{
	struct t38_ifp p;
	zero(p);
	p.data = 1;
	p.type = t38_kind == T38_TX_V21 ? T38_DATA_V21 : rates[rate].t38_data;
	if (n > 0) {
		p.field[p.nfields].type = type;
		p.field[p.nfields].data = d;
		p.field[p.nfields++].len = n;
	}
	if (end >= 0)
		p.field[p.nfields++].type = end;
	if (!tx_mute && cfg.t38_tx)
		cfg.t38_tx(cfg.ctx, &p);
}

/* the transmission's next HDLC frame into buf, its octets the T.38 way
   round: our V.21 frames, or the ECM block's (FCD, RCP); its length,
   -1 after the last */
s16 T30::t38_get_frame(unsigned char *buf)
{
	s16 n;
	if (t38_kind == T38_TX_V21) {
		if (cur_frame >= nframes)
			return -1;
		n = frames[cur_frame].len;
		memcpy(buf, frames[cur_frame++].data, n);
	} else {
		n = hdlc_tx_next(HdlcEcm(), buf, 4 + ECM_SIZE);
		if (n < 0)
			return -1;
	}
	t38_reverse(buf, buf, n);
	return n;
}

/* the data the line has had time for (t38_due octets), in packets of
   the modulation's size; the last with its end, then the tail */
void T30::t38_flush()
{
	unsigned char buf[T38_CHUNK_MAX];
	s16 max = t38_kind == T38_TX_V21 ? T38_V21_MAX :
		cfg.t38_max_data > 0 && cfg.t38_max_data < T38_CHUNK_MAX ?
		cfg.t38_max_data : T38_CHUNK_MAX;

	while (tx_on && t38_step == T38_STEP_DATA && t38_due > 0) {
		s16 n = t38_due < max ? t38_due : max;
		if (t38_kind == T38_TX_V21 || t38_kind == T38_TX_ECM) {
			s16 left;
			if (t38_frame_len < 0) {
				t38_frame_len = t38_get_frame(t38_frame);
				t38_frame_pos = 0;
				if (t38_frame_len < 0) {
					/* (no frame at all) */
					t38_data(0, nullptr, 0, T38_HDLC_SIG_END);
					t38_step = T38_STEP_TAIL;
					t38_wait = ms2samples(100, srate);
					break;
				}
			}
			left = t38_frame_len - t38_frame_pos;
			if (n < left) {
				t38_data(T38_HDLC_DATA, t38_frame + t38_frame_pos,
					 n, -1);
				t38_frame_pos += n;
				t38_due -= n;
				continue;
			}
			/* the rest of the frame: is it the last? */
			t38_next_len = t38_get_frame(t38_next);
			t38_data(T38_HDLC_DATA, t38_frame + t38_frame_pos, left,
				 t38_next_len >= 0 ? T38_HDLC_FCS_OK :
				 T38_HDLC_FCS_OK_SIG_END);
			t38_due -= left;
			t38_debt = 3;           /* its FCS and a flag */
			if (t38_next_len < 0) {
				t38_step = T38_STEP_TAIL;
				t38_wait = ms2samples(100, srate);
				break;
			}
			memcpy(t38_frame, t38_next, t38_next_len);
			t38_frame_len = t38_next_len;
			t38_frame_pos = 0;
		} else {
			/* T.4: the TCF's zeros, or the page's octets */
			size_t left = t38_t4_len - t38_t4_pos;
			s16 last = static_cast<size_t>(n) >= left;
			s32 k;
			if (last)
				n = static_cast<s16>(left);
			memset(buf, 0, n);
			if (t38_kind == T38_TX_PAGE)
				for (k = 0; k < n * 8; k++) {
					size_t b = (t38_t4_pos + k / 8) * 8 + k % 8;
					if (b < page_bits.n &&
					    t4_bits_get(&page_bits, b))
						buf[k / 8] |= 0x80 >> (k % 8);
				}
			t38_data(last ? T38_T4_SIG_END : T38_T4_DATA, buf, n,
				 -1);
			t38_t4_pos += n;
			t38_due -= n;
			if (last) {
				t38_step = T38_STEP_TAIL;
				t38_wait = ms2samples(60, srate);
				break;
			}
		}
	}
	if (t38_step != T38_STEP_DATA)
		t38_due = 0;
}

/* a sample's time of the transmission: its steps, and in its data the
   octets the modulation would have sent by now */
void T30::t38_tx_sample()
{
	const struct rate *r = &rates[rate];
	s16 fast = t38_kind != T38_TX_V21;

	if (t38_step == T38_STEP_DATA) {
		t38_acc += fast ? r->bps : 300;
		if (t38_acc >= 8L * srate) {
			t38_acc -= 8L * srate;
			if (t38_debt)
				t38_debt--;
			else
				t38_due++;
			if (t38_due >= T38_CHUNK_MAX)
				t38_flush();
		}
		return;
	}
	if (t38_step == T38_STEP_SILENCE && t38_wait < 0) {
		t38_ind(T38_IND_NO_SIGNAL);
		t38_wait = ms2samples(75, srate);
	}
	if (--t38_wait > 0)
		return;
	switch (t38_step) {
	case T38_STEP_SILENCE:
		/* the indicator, and the training's time (HDLC: and its
		   flags': V.21 a second, ECM 200 ms) */
		t38_ind(!fast ? T38_IND_V21_PREAMBLE :
			r->t38_ind + (r->family == 2 && t38_long_train));
		t38_step = T38_STEP_TRAIN;
		t38_wait = ms2samples(!fast ? 1000 :
				      (t38_long_train ? r->long_train_ms :
				       r->train_ms) +
				      (t38_kind == T38_TX_ECM ? 200 : 0), srate);
		break;
	case T38_STEP_TRAIN:
		t38_step = T38_STEP_DATA;
		break;
	default:
		/* the tail is over */
		t38_ind(T38_IND_NO_SIGNAL);
		t38_kind = T38_TX_NONE;
		tx_done();
		break;
	}
}

/* a sample's time without a transmission: CED as its indicator (after
   200 ms of no-signal), and the end of a gap.  No CNG: the call is over
   on T.38 because it is a fax call, and a gateway that plays a CNG
   holds what comes after it until it hears the other machine's V.21
   (spandsp's: a DIS already on its way when the CNG came keeps our DCS
   back till the DIS after it, into which it goes) */
void T30::t38_sample()
{
	if (tx_on) {
		t38_tx_sample();
		return;
	}
	if (hdx) {
		/* V.34 over T.38: the modem's packets; answering, the ANSam
		   for the CED; only the gaps go by */
		if (state == S_CED && count == ms2samples(ANS_SILENCE_MS, srate))
			t38_ind(T38_IND_V8_ANSAM);
		else if (state == S_GAP && --gap <= 0)
			(this->*after_gap)();
		return;
	}
	switch (state) {
	case S_CNG:
		if (cng && count == 0)
			t38_ind(T38_IND_NO_SIGNAL);
		break;
	case S_CED:
		if (count == 0)
			t38_ind(T38_IND_NO_SIGNAL);
		else if (count == ms2samples(ANS_SILENCE_MS, srate))
			t38_ind(T38_IND_CED);
		else if (count >= ms2samples(FAX_CED_END_MS, srate))
			send_dis();
		break;
	case S_GAP:
		if (--gap <= 0)
			(this->*after_gap)();
		break;
	default:
		break;
	}
}

/* a frame that came whole (the other end saw its FCS good) into msg[];
   the final one makes the message ready */
void T30::t38_frame_in(const unsigned char *d, s16 len)
{
	if (len < 3 || nmsg >= MAX_FRAMES * 2 || d[0] != HDLC_ADDR)
		return;
	memcpy(msg[nmsg], d, len);
	msg_len[nmsg++] = len;
	if (d[1] & HDLC_FINAL)
		msg_ready = 1;
}

/* T.4 octets (the first bit at the top): the TCF's longest run of zeros,
   or the page's bits up to its RTC */
void T30::t38_t4_in(const unsigned char *d, s32 n)
{
	for (s32 k = 0; k < n * 8; k++) {
		s16 bit = d[k / 8] >> (7 - k % 8) & 1;
		if (state == S_RX_TCF) {
			tcf_trained = 1;
			if (bit)
				zero_run = 0;
			else if (++zero_run > max_zero_run)
				max_zero_run = zero_run;
		} else if (state == S_RX_PAGE && rx_page_on) {
			page_heard = 1;
			t4rx.bit(bit);
			line_time_check();
			if (state != S_RX_PAGE)
				return;
			if (t4rx.done) {
				/* RTC: the rest is no page */
				page_done();
				return;
			}
		} else {
			return;
		}
	}
	if (state == S_RX_PAGE)
		start_timer(T2_MS);     /* (a page may take minutes) */
}

/* the carrier went (a sig-end, or no-signal): the TCF, page or ECM block
   is over, and a message without its final frame ends */
void T30::t38_signal_end()
{
	if (state == S_RX_TCF && tcf_trained)
		tcf_done();
	else if (state == S_RX_PAGE && rx_page_on && page_heard)
		page_done();
	else if (state == S_RX_ECM && t38_heard)
		ecm_block_end();
	if (nmsg)
		take_message();
}

/* an IFP packet: indicators for the carrier, V.21 frames into messages,
   the fast modulation's data to the TCF, the page or the ECM block */
void T30::t38_rx(const struct t38_ifp *p)
{
	s16 k, end = 0;

	if (!p->data) {
		if (p->type == T38_IND_NO_SIGNAL) {
			t38_signal_end();
		} else if (p->type == T38_IND_V21_PREAMBLE) {
			t38_hdlc_len = 0;
			t38_hdlc_lost = 0;
			/* the answer has begun (its flags): T4 again for its
			   frames, as a gateway between may be late with them */
			if (timer && timer < ms2samples(T4_MS, srate))
				start_timer(T4_MS);
		} else if (p->type >= T38_IND_V27_2400 &&
			   p->type <= T38_IND_V17_14400_LONG) {
			t38_heard = 1;
			if (state == S_RX_PAGE)
				page_heard = 1;
		}
		return;
	}
	if (p->type == T38_DATA_V21) {
		for (k = 0; k < p->nfields; k++) {
			const struct t38_field *f = &p->field[k];
			switch (f->type) {
			case T38_HDLC_DATA:
				if (t38_hdlc_len + f->len <= RX_FRAME_MAX) {
					t38_reverse(t38_hdlc + t38_hdlc_len, f->data,
						    f->len);
					t38_hdlc_len += f->len;
				}
				break;
			case T38_HDLC_FCS_OK:
			case T38_HDLC_FCS_OK_SIG_END:
				if (t38_hdlc_lost)
					DSP_DBG("t30: T.38 frame: a packet "
						"of it lost\n");
				else
					t38_frame_in(t38_hdlc, t38_hdlc_len);
				t38_hdlc_len = 0;
				t38_hdlc_lost = 0;
				end |= f->type == T38_HDLC_FCS_OK_SIG_END;
				break;
			case T38_HDLC_FCS_BAD:
			case T38_HDLC_FCS_BAD_SIG_END:
			case T38_HDLC_SIG_END:
				DSP_DBG("t30: T.38 frame: %s\n",
					f->type == T38_HDLC_SIG_END ? "end" :
					"bad FCS");
				t38_hdlc_len = 0;
				t38_hdlc_lost = 0;
				end |= f->type != T38_HDLC_FCS_BAD;
				break;
			default:
				break;
			}
		}
		if (msg_ready || (end && nmsg))
			take_message();
		return;
	}
	/* the fast modulation */
	t38_heard = 1;
	for (k = 0; k < p->nfields && state != S_DONE; k++) {
		const struct t38_field *f = &p->field[k];
		switch (f->type) {
		case T38_T4_DATA:
		case T38_T4_SIG_END:
			t38_t4_in(f->data, f->len);
			if (f->type == T38_T4_SIG_END)
				t38_signal_end();
			break;
		case T38_HDLC_DATA:
			if (state == S_RX_ECM &&
			    t38_ecm_len + f->len <= ECM_RX_MAX) {
				t38_reverse(t38_ecm + t38_ecm_len, f->data,
					    f->len);
				t38_ecm_len += f->len;
				start_timer(T2_MS);
			}
			break;
		case T38_HDLC_FCS_OK:
		case T38_HDLC_FCS_OK_SIG_END:
			if (state == S_RX_ECM && !t38_ecm_lost)
				ecm_frame_in(t38_ecm, t38_ecm_len);
			t38_ecm_len = 0;
			t38_ecm_lost = 0;
			if (f->type == T38_HDLC_FCS_OK_SIG_END)
				t38_signal_end();
			break;
		case T38_HDLC_FCS_BAD:
		case T38_HDLC_FCS_BAD_SIG_END:
		case T38_HDLC_SIG_END:
			t38_ecm_len = 0;
			t38_ecm_lost = 0;
			if (f->type != T38_HDLC_FCS_BAD)
				t38_signal_end();
			break;
		default:
			break;
		}
	}
	/* RCP: the block is over */
	if (state == S_RX_ECM && ecm_rcp)
		ecm_block_end();
}


/*
 *    V.34 half-duplex (T.30 Annex F)
 */

/* V.8 found no V.34 half-duplex fax at the other end: the modem goes,
   and the call goes on with V.21 (answering: our DIS, the ANSam was
   the CED; calling: the DIS that came, or CNG until it comes) */
void T30::hdx_drop()
{
	DSP_DBG("t30: no V.34 half-duplex: V.21 and the fax modulations\n");
	cfg.v34->free(hdx);
	hdx = nullptr;
	if (!cfg.sending && state == S_CED)
		gap_then(RESPONSE_GAP_MS, &T30::send_dis);
}

/* the modem's next bit: on the primary channel the ECM block's (-1 at
   its end), on the control channel our frames, else flags */
s16 T30::hdx_get_bit(s16 primary)
{
	s16 b;
	if (primary) {
		if (state != S_ECM_TX || pri_end)
			return -1;
		b = EcmTx::hdlc_tx_bit();
		if (b == FAX_BIT_END) {
			pri_end = 1;
			return -1;
		}
		return b;
	}
	if (cc_tx) {
		b = V21Tx::hdlc_tx_bit();
		if (b != FAX_BIT_END)
			return b;
		cc_tx = 0;
		tx_done();
		if (cc_tx)
			return V21Tx::hdlc_tx_bit();
	}
	b = (0x7e >> cc_flag) & 1;
	cc_flag = (cc_flag + 1) & 7;
	return b;
}

/* a bit from the modem: the ECM block's on the primary channel, the
   remote's frames on the control channel */
void T30::hdx_put_bit(s16 primary, s16 bit)
{
	if (state == S_DONE)
		return;
	if (primary) {
		if (state == S_RX_ECM) {
			EcmRx::hdlc_rx_bit(bit);
			/* (a block may take longer than T2: the timer for
			   its start, and for the bits stopping) */
			start_timer(T2_MS);
		}
		return;
	}
	V21Rx::hdlc_rx_bit(bit);
	if (msg_ready)
		take_message();
}

/* the modem's ev (enum t30_hdx_event): its control channel up (the
   first time: answering, our DIS on it; after the primary channel: the
   PPS), the primary channel gone (receiving: the command follows) */
void T30::hdx_event(s16 ev)
{
	if (state == S_DONE)
		return;
	switch (ev) {
	case T30_HDX_CC_UP:
		if (!v34_on) {
			v34_on = 1;
			cng = 0;
			restart_v21();
			DSP_DBG("t30: V.34 half-duplex, the primary channel "
				"at %" PRId32 " bit/s\n",
				cfg.v34->rate(hdx));
			if (!cfg.sending)
				send_dis();
		} else if (state == S_ECM_TX) {
			tx_done();
		}
		break;
	case T30_HDX_PRIMARY_DOWN:
		if (state == S_RX_ECM)
			ecm_block_end();
		break;
	default:
		break;
	}
}

/* (t30_hdx_host) */
static s16 hdx_get_bit_cb(void *ctx, s16 primary)
{
	return static_cast<T30 *>(ctx)->hdx_get_bit(primary);
}

/* (t30_hdx_host) */
static void hdx_put_bit_cb(void *ctx, s16 primary, s16 bit)
{
	static_cast<T30 *>(ctx)->hdx_put_bit(primary, bit);
}

/* (t30_hdx_host) */
static void hdx_event_cb(void *ctx, s16 ev)
{
	static_cast<T30 *>(ctx)->hdx_event(ev);
}


/*
 *    the machine
 */

/* the timer ran out: a command again, or the end of the call */
void T30::on_timeout()
{
	/* a V.21 message still coming in (its carrier on, MSG_MAX_MS at
	   most): no time-out yet (T.30 Figure 5-2, flags detected) */
	switch (state) {
	case S_CNG: case S_WAIT_DCS: case S_WAIT_CFR: case S_WAIT_MCF:
	case S_WAIT_PPS_RESP: case S_WAIT_CTR: case S_WAIT_POST:
	case S_WAIT_PPS: case S_WAIT_DCN:
		if (!tx_on && !cfg.t38 && v21.carrier &&
		    v21.carrier_run < ms2samples(MSG_MAX_MS, srate)) {
			start_timer(MSG_STEP_MS);
			return;
		}
		break;
	default:
		break;
	}
	switch (state) {
	case S_WAIT_DCS:
		/* no answer to the DIS: again, for T1 */
		if (++tries >= T1_MS / (T4_MS + 2000))
			send_dcn(T30_ERR_NO_RESPONSE);
		else
			send_dis_dtc(x_bit);    /* (the caller polls) */
		break;
	case S_RX_TCF:
		/* the training check never came right */
		tcf_done();
		break;
	case S_RX_PAGE:
	case S_WAIT_POST:
	case S_WAIT_PPS:
		send_dcn(T30_ERR_NO_RESPONSE);
		break;
	case S_RX_ECM:
		/* no block, or the end of one went by: the command may still
		   come */
		ecm_block_end();
		break;
	case S_WAIT_DCN:
		finish(T30_OK);
		break;
	case S_CNG:
		send_dcn(T30_ERR_NO_RESPONSE);
		break;
	case S_WAIT_CFR:
		if (++tries >= TRIES)
			send_dcn(T30_ERR_NO_RESPONSE);
		else
			gap_then(0, &T30::send_dcs);
		break;
	case S_WAIT_MCF:
		if (++tries >= TRIES)
			send_dcn(T30_ERR_NO_RESPONSE);
		else
			gap_then(0, &T30::send_post_page);
		break;
	case S_WAIT_PPS_RESP:
		if (++tries >= TRIES)
			send_dcn(T30_ERR_NO_RESPONSE);
		else
			gap_then(0, rnr_count ? &T30::send_rr :
				 ecm_eor ? &T30::send_eor : &T30::send_pps);
		break;
	case S_WAIT_CTR:
		if (++tries >= TRIES)
			send_dcn(T30_ERR_NO_RESPONSE);
		else
			gap_then(0, &T30::send_ctc);
		break;
	case S_HOST:
		if (waiting == T30_WAIT_RESPONSE) {
			/* T3: no operator, MCF or RTN */
			pri_req = 0;
			t30_resume(this);
			break;
		}
		send_dcn(T30_ERR_HOST);
		break;
	default:
		break;
	}
}

/* the transmitter finished */
void T30::tx_done()
{
	tx_on = 0;
	tx_mute = 0;
	restart_v21();
	switch (state) {
	case S_TX_FRAMES:
		if (after_tx == S_DONE) {
			finish(result == T30_RUNNING ? T30_OK : result);
		} else if (after_tx == S_TCF) {
			gap_then(RESPONSE_GAP_MS, &T30::send_tcf);
		} else if (after_tx == S_RX_PAGE) {
			start_page_rx();
		} else if (after_tx == S_RX_ECM) {
			start_ecm_rx();
		} else if (after_tx == S_PRI) {
			suspend();
		} else if (after_tx == S_CED) {
			gap_then(RESPONSE_GAP_MS, &T30::send_dis);
		} else {
			set_state(after_tx);
			/* (the CFR after a DCS with local TCF: T4 after the
			   time the TCF would have had, which the far
			   gateway's own TCF takes) */
			start_timer(after_tx == S_WAIT_DCN ? T2_MS :
				    after_tx == S_WAIT_CFR && !v34_on ?
				    T4_MS + RESPONSE_GAP_MS +
				    rates[rate].long_train_ms + 1500 :
				    T4_MS);
		}
		break;
	case S_TCF:
		set_state(S_WAIT_CFR);
		start_timer(T4_MS);
		break;
	case S_PAGE:
		gap_then(RESPONSE_GAP_MS, &T30::send_post_page);
		break;
	case S_ECM_TX:
		gap_then(RESPONSE_GAP_MS, &T30::send_pps);
		break;
	default:
		break;
	}
}

/* a sample of a tone of freq Hz at the CED level, by the state's count */
f32 T30::tone(f32 freq)
{
	return FAX_CED_RMS * 1.41421f *
		sinf(2 * static_cast<f32>(M_PI) * freq * count / srate);
}

/* the next output sample: the transmitter, else CNG, CED or silence;
   the end of a gap starts what follows it */
f32 T30::tx_sample()
{
	f32 y = 0;
	s32 c = count;

	if (tx_on) {
		y = tx_mute ? (tx.sample(), 0.0f) : tx.sample();
		if (tx.done)
			tx_done();
		return y;
	}
	if (hdx) {
		/* the modem's line: only the gaps go by */
		if (state == S_GAP && --gap <= 0)
			(this->*after_gap)();
		return 0;
	}
	switch (state) {
	case S_CNG:
		/* 1100 Hz, 0.5 s on, 3 s off */
		if (cng && c % ms2samples(3500, srate) < ms2samples(500, srate))
			y = tone(1100) * 0.5f;
		break;
	case S_CED:
		y = fax_ced_sample(c, srate);
		if (c >= ms2samples(FAX_CED_END_MS, srate))
			send_dis();
		break;
	case S_GAP:
		if (--gap <= 0)
			(this->*after_gap)();
		break;
	default:
		break;
	}
	return y;
}

/* an input sample to the receivers (none while transmitting): the ends
   of the TCF, a page or an ECM block, and the messages that came */
void T30::rx_sample(f32 x)
{
	if (tx_on || state == S_DONE || v34_on)
		return;
	if (hdx && !cfg.sending)
		return;
	v21.sample(x);
	if (fast_on) {
		fast.sample(x);
		if (state == S_RX_PAGE && fast.stage != FaxRx::RXS_SEARCH)
			page_heard = 1;
		if (state == S_RX_TCF && tcf_trained &&
		    !fast.carrier) {
			tcf_done();
		} else if (state == S_RX_PAGE && fast.trained &&
			   fast.carrier_run < -ms2samples(100, srate)) {
			page_done();
		} else if (state == S_RX_PAGE && fast.trained &&
			   rx_page_on && t4rx.done) {
			/* RTC: the rest is no page */
			page_done();
		} else if (state == S_RX_PAGE && rx_page_on &&
			   t4rx.line_too_long(rates[rate].bps)) {
			line_time_check();
		} else if (state == S_RX_PAGE && fast.trained) {
			/* the page may take minutes: the timer only for
			   the start of it */
			start_timer(T2_MS);
		} else if (state == S_RX_ECM &&
			   (ecm_rcp || (fast.trained &&
			    fast.carrier_run < -ms2samples(100, srate)))) {
			/* RCP: the block is over, before the receiver can
			   take the V.21 command after it for its signal
			   (what it keeps trains the next block) */
			ecm_block_end();
		} else if (state == S_RX_ECM && fast.trained) {
			start_timer(T2_MS);
		}
	}
	/* a whole message (or what came before the carrier went); calling,
	   in V.8 still, the answerer's DIS: it has no V.8 */
	if (msg_ready || (nmsg && !v21.carrier && V21Rx::hdlc_rx_idle())) {
		if (hdx)
			hdx_drop();
		take_message();
	}
}

/* a message came (its frames up to the final one, or those before the
   carrier went): to the answering machine's handling, or the calling
   one's */
void T30::take_message()
{
	if (nmsg) {
		if (cfg.sending) {
			rx_message();
			if (state != S_DONE)
				sender_message();
		} else {
			rx_message();
		}
	}
	nmsg = 0;
	msg_ready = 0;
}

/* n samples of 16 bit audio in and out (in NULL: silence, out NULL:
   none wanted), the timers by them */
void t30_process(T30 *t, const s16 *in, s16 *out, s32 n)
{
	s32 i;
	s16 *mout = nullptr;
	/* V.34: the modem's line (its callbacks move the machine), the
	   machine's timers after it */
	if (t->hdx && t->state != S_DONE) {
		static const s16 none[160] = { 0 };
		s16 tmp[160];
		for (i = 0; i < n && t->hdx; ) {
			s32 k = n - i < 160 ? n - i : 160;
			s16 *o = out ? out + i : tmp;
			if (t->cfg.v34->process(t->hdx, in ? in + i : none, o,
						k) < 0) {
				if (t->v34_on) {
					DSP_DBG("t30: V.34 failed\n");
					t->finish(T30_ERR_NO_RESPONSE);
					break;
				}
				t->hdx_drop();
				break;
			}
			i += k;
		}
		if (t->hdx)
			mout = out;
	}
	for (i = 0; i < n; i++) {
		f32 x = in ? in[i] : 0;
		f32 y = 0;
		if (mout) {
			/* (the modem's samples are out already) */
			if (t->state != S_DONE) {
				t->tx_sample();
				t->rx_sample(x);
				t->count++;
				t->clock++;
				if (t->timer && --t->timer == 0)
					t->on_timeout();
				if (t->t1 && --t->t1 == 0 &&
				    t->state == S_CNG)
					t->finish(T30_ERR_NO_FAX);
			}
			if (!t->hdx)
				mout = nullptr; /* (dropped: ours again) */
			continue;
		}
		if (t->state != S_DONE) {
			y = t->tx_sample();
			t->rx_sample(x);
			t->count++;
			t->clock++;
			if (t->timer && --t->timer == 0)
				t->on_timeout();
			if (t->t1 && --t->t1 == 0 && t->state == S_CNG)
				t->finish(T30_ERR_NO_FAX);
		}
		if (out)
			out[i] = dsp_clip16(y);
	}
}

/* n samples' time of T.38: what goes out by then, and the timers */
void t30_t38_time(T30 *t, s32 n)
{
	s32 i;
	/* V.34 over T.38: the modem's time first (its callbacks move the
	   machine) */
	if (t->hdx && t->cfg.t38 && t->state != S_DONE &&
	    t->cfg.v34->process(t->hdx, nullptr, nullptr, n) < 0) {
		if (t->v34_on) {
			DSP_DBG("t30: V.34 over T.38 failed\n");
			t->finish(T30_ERR_NO_RESPONSE);
		} else {
			t->hdx_drop();
		}
	}
	for (i = 0; i < n && t->state != S_DONE; i++) {
		t->t38_sample();
		t->count++;
		t->clock++;
		if (t->timer && --t->timer == 0)
			t->on_timeout();
		if (t->t1 && --t->t1 == 0 && t->state == S_CNG)
			t->finish(T30_ERR_NO_FAX);
	}
	if (t->state != S_DONE)
		t->t38_flush();
}

/* a T.38 packet that came */
void t30_t38_rx(T30 *t, const struct t38_ifp *p)
{
	if (t->state == S_DONE)
		return;
	/* (V.34 over T.38: the V.8 and V.34 packets the modem's) */
	if (t->hdx && t->cfg.t38 && t38_v34_rx(t->hdx, p))
		return;
	t->t38_rx(p);
}

/* a T.38 packet lost: the HDLC frames it was in are not had (an ECM
   frame missing is asked for again with PPR, a V.21 one by the timers),
   rather than taken with a gap at their FCS_OK */
void t30_t38_lost(T30 *t)
{
	/* (until the frame's end, or the next V.21 preamble or fast
	   training) */
	t->t38_hdlc_lost = 1;
	t->t38_ecm_lost = 1;
	if (t->hdx && t->cfg.t38)
		t38_v34_lost(t->hdx);
}

/* a fax machine for one call; a sender with no first page ends at once
   (T30_ERR_DOCUMENT).  NULL when out of memory */
T30 *t30_create(const struct t30_config *cfg)
{
	T30 *t = new (std::nothrow) T30();
	if (!t)
		return nullptr;
	t->cfg = *cfg;
	t->x_bit = cfg->sending ? 1 : 0;
	t->srate = cfg->srate ? cfg->srate : 8000;
	t->t38_last_ind = -1;
	t->width = T4_WIDTH;
	t->length = 2;
	t30_set_nsf(t, cfg->nsf, cfg->nsf_len);
	if (!t->cfg.max_bps)
		t->cfg.max_bps = 14400;
	t->result = T30_RUNNING;
	/* test: DSP_T30_LOSE=<fcf in hex>[:<n>], see send_frames() */
	if (const char *v = env("DSP_T30_LOSE")) {
		char *e;
		t->lose_fcf = static_cast<int>(strtol(v, &e, 16)) &
			0xfe;
		t->lose_n = *e == ':' ? atoi(e + 1) : 1;
		if (t->lose_n < 1)
			t->lose_fcf = 0;
	}
	t->rnr_test = !cfg->sending && env("DSP_T30_RNR") != nullptr;
	t->ppr_test = !cfg->sending && env("DSP_T30_PPR") != nullptr;
	if (!cfg->sending && cfg->ecm)
		t->ecm_rx.assign(static_cast<size_t>(ECM_FRAMES) * ECM_SIZE, 0);
	t->restart_v21();
	/* V.34 half-duplex: the modem has the line from the start (V.8
	   instead of CNG and CED) */
	if (cfg->v34 && !cfg->t38 && cfg->ecm) {
		struct t30_hdx_host h = { t, hdx_get_bit_cb, hdx_put_bit_cb,
					  hdx_event_cb };
		t->hdx = cfg->v34->create(cfg->modem, cfg->sending,
					  !cfg->v34_poll, t->srate, &h);
		if (!t->hdx)
			DSP_DBG("t30: no V.34 half-duplex modem\n");
	} else if (cfg->t38 && cfg->t38_v34 && cfg->ecm && cfg->t38_tx) {
		/* (over T.38: its V.8 and V.34 packets instead) */
		struct t30_hdx_host h = { t, hdx_get_bit_cb, hdx_put_bit_cb,
					  hdx_event_cb };
		t->cfg.v34 = t38_v34_ops();
		t->hdx = t38_v34_create(cfg->sending, !cfg->v34_poll, t->srate,
					33600, &h, cfg->t38_tx, cfg->ctx,
					cfg->t38_max_data);
		if (!t->hdx)
			DSP_DBG("t30: no V.34 half-duplex over T.38\n");
	}
	if (cfg->sending) {
		t->set_state(S_CNG);
		t->cng = 1;
		t->t1 = ms2samples(T1_MS, t->srate);
		/* the first page now: no document, no call (the host's
		   come later) */
		if (t->cfg.host)
			;
		else if (!t->load_next())
			t->finish(T30_ERR_DOCUMENT);
		else
			t->next_page_or_end();
	} else {
		t->set_state(S_CED);
	}
	return t;
}

/* free the machine and the pages it holds */
void t30_free(T30 *t)
{
	if (!t)
		return;
	t->stop_fast();
	if (t->hdx)
		t->cfg.v34->free(t->hdx);
	if (t->rx_page_on) {
		t->t4rx.release();
		t->rx_page.release();
	}
	if (t->have_page)
		t->page.release();
	if (t->have_next)
		t->next.release();
	t->page_bits.release();
	delete t;
}

/* how the call goes, into s */
void t30_get_status(T30 *t, struct t30_status *s)
{
	zero(*s);
	s->result = t->result;
	s->done = t->state == S_DONE;
	/* sending: the MCF to our EOP made it OK (send_dcn()); receiving:
	   our MCF to its EOP (t30_hangup() and the T2 of S_WAIT_DCN end it
	   OK) */
	s->complete = t->cfg.sending ? t->result == T30_OK :
		t->eop_acked && (t->result == T30_RUNNING ||
				 t->result == T30_OK);
	s->pages = t->pages;
	s->bps = t->v34_on && t->hdx ? t->cfg.v34->rate(t->hdx) :
		rates[t->rate].bps;
	s->v34 = t->v34_on;
	s->fine = t->fine;
	s->ecm = t->ecm_on;
	s->t85 = t->t85;
	s->mr = t->mr && !t->mmr && !t->t85 && !t->jpeg && !t->t43 && !t->mrc && !t->bft;
	s->width = t->width;
	s->length = t->length;
	s->duplex = t->duplex;
	s->unc = t->unc && (t->mr || t->mmr) && !t->t85 && !t->jpeg && !t->t43 && !t->mrc && !t->bft;
	s->mmr = t->mmr && !t->t85 && !t->jpeg && !t->t43 && !t->mrc && !t->bft;
	s->jpeg = t->jpeg;
	s->jpeg_bits = t->jpeg ? t->jpeg_bits : 0;
	s->jpeg_ycc = t->jpeg_ycc;
	s->t43 = t->t43;
	s->mrc = t->mrc;
	s->mrc_mode = t->mrc_mode;
	s->mrc_ycc = t->mrc ? t->mrc_ycc : 0;
	s->bft = t->bft;
	s->files = t->files;
	s->files_left_out = t->files_left_out;
	copy_array(s->remote_ident, t->remote_ident);
	copy_array(s->remote_sub, t->remote_sub);
	copy_array(s->remote_sep, t->remote_sep);
	copy_array(s->remote_pwd, t->remote_pwd);
	s->interrupt = t->interrupt;
	copy_array(s->remote_nsf, t->remote_nsf);
	copy_array(s->remote_nss, t->remote_nss);
	copy_array(s->remote_nsc, t->remote_nsc);
	s->remote_nsf_len = t->remote_nsf_len;
	s->remote_nss_len = t->remote_nss_len;
	s->remote_nsc_len = t->remote_nsc_len;
	s->phase = state_name[t->state];
	s->waiting = t->state == S_HOST ? t->waiting : T30_WAIT_NONE;
	s->remote_bps = t->remote_bps;
	s->remote_fine = t->remote_fine;
	s->remote_ecm = t->remote_ecm;
	s->remote_width = t->dis_len ? t->remote_width_of() : 0;
	s->remote_length = t->dis_len ? dcs_length(t->dis, t->dis_len) : 2;
	s->remote_poll = t->remote_poll;
	s->sending = t->cfg.sending;
}

/* the far end hung up: the end of the call */
void t30_hangup(T30 *t)
{
	/* the sender may hang up as soon as its DCN is out, before the end
	   of it got here: the document is complete once its EOP had our
	   MCF */
	if (t->state != S_DONE)
		t->finish(!t->cfg.sending && t->eop_acked ? T30_OK :
		       T30_ERR_HANGUP);
}

/* (t30.h) the host has what the machine waits for */
void t30_resume(T30 *t)
{
	if (t->state != S_HOST)
		return;
	t->waiting = T30_WAIT_NONE;
	(t->*(t->after_host))();
}

/* (t30.h) T.38 from now on, or the audio again */
void t30_set_t38(T30 *t, s16 on, s32 max_data, s16 local_tcf)
{
	s16 was_fast = t->fast_on;

	if (on) {
		t->cfg.t38_max_data = max_data;
		t->cfg.t38_local_tcf = local_tcf;
	}
	if ((on != 0) == (t->cfg.t38 != 0))
		return;
	if (t->hdx) {
		DSP_DBG("t30: on V.34 half-duplex: no T.38\n");
		return;
	}
	DSP_DBG("t30: %s from now on, in %s\n", on ? "T.38" : "the audio",
		state_name[t->state]);
	t->stop_fast();
	t->cfg.t38 = on;
	t->t38_kind = T38_TX_NONE;
	t->t38_last_ind = -1;
	t->restart_v21();
	if (was_fast)
		t->start_fast(0);
	if (t->tx_on) {
		/* what was going out, again from its start */
		t->tx_on = 0;
		t->tx_mute = 0;
		switch (t->state) {
		case S_TX_FRAMES:
			t->send_frames(t->after_tx);
			break;
		case S_TCF:
			/* (local TCF: none on T.38, the CFR next) */
			if (on && local_tcf)
				t->tx_done();
			else
				t->send_tcf();
			break;
		case S_PAGE:
			t->send_page();
			break;
		case S_ECM_TX:
			t->send_ecm_burst();
			break;
		default:
			break;
		}
	} else if (on && t->state == S_CED &&
		   t->count >= ms2samples(ANS_SILENCE_MS, t->srate)) {
		t->t38_ind(T38_IND_CED);
	}
}

/* (t30.h) the host polls: CIG and DTC instead of the DCS */
s16 t30_poll(T30 *t)
{
	if (t->state != S_HOST || t->waiting != T30_WAIT_DCS || !t->x_bit ||
	    !t->remote_poll)
		return -1;
	/* (V.34: V.8 said who sends) */
	if (t->v34_on && t->hdx && t->cfg.v34->source(t->hdx))
		return -1;
	t->waiting = T30_WAIT_NONE;
	t->tries = 0;
	t->gap_then(RESPONSE_GAP_MS, &T30::send_dtc);
	return 0;
}

/* (t30.h) the session of the host's next DCS */
void t30_session(T30 *t, s16 fine, s32 max_bps, s16 ecm, s16 width)
{
	t->host_width = width;
	t->cfg.fine = fine;
	t->cfg.max_bps = max_bps ? max_bps : 14400;
	t->cfg.ecm = ecm;
}

/* (t30.h) a procedure interrupt at the next post-page command or
   response (at once, waiting for the host after a PRI-Q) */
void t30_interrupt(T30 *t, s16 pin)
{
	t->pri_req = 1;
	t->pri_pin = pin ? 1 : 0;
}

/* (t30.h) phase B again after a procedure interrupt: answer (our DIS)
   or call (the remote's DIS) */
void t30_restart(T30 *t, s16 answer)
{
	if (t->state != S_HOST || t->waiting != T30_WAIT_RESUME)
		return;
	t->waiting = T30_WAIT_NONE;
	t->interrupt = 0;
	t->pri_req = t->pri_sent = 0;
	t->tries = 0;
	t->restart_v21();
	if (answer) {
		t->cfg.sending = 0;
		t->x_bit = 0;
		t->gap_then(RESPONSE_GAP_MS, &T30::send_dis);
	} else {
		t->cfg.sending = 1;
		t->x_bit = 1;
		t->cng = 0;
		t->set_state(S_CNG);
		t->start_timer(T1_MS);
	}
}

/* (t30.h) the FIF of our next non-standard frame, a copy */
void t30_set_nsf(T30 *t, const unsigned char *d, s16 len)
{
	if (!d || len < 0)
		len = 0;
	if (len > T30_NSF_MAX)
		len = T30_NSF_MAX;
	if (len)
		memcpy(t->nsf_buf, d, static_cast<size_t>(len));
	t->cfg.nsf = t->nsf_buf;
	t->cfg.nsf_len = len;
}

/* (t30.h) the host ends the call: a DCN, unless it is over (or one is
   going out) */
void t30_abort(T30 *t)
{
	if (t->state == S_DONE ||
	    (t->state == S_TX_FRAMES && t->after_tx == S_DONE))
		return;
	t->stop_fast();
	if (t->tx_on) {
		t->tx_on = 0;
		t->tx_mute = 0;
	}
	t->send_dcn(T30_ERR_HOST);
}

/* a result for the log */
const char *t30_result_text(enum t30_result r)
{
	switch (r) {
	case T30_RUNNING: return "in progress";
	case T30_OK: return "OK";
	case T30_ERR_NO_FAX: return "no fax machine";
	case T30_ERR_INCOMPATIBLE: return "incompatible";
	case T30_ERR_TRAINING: return "training failed";
	case T30_ERR_NO_RESPONSE: return "no response";
	case T30_ERR_PAGE: return "page not received";
	case T30_ERR_HANGUP: return "hung up";
	case T30_ERR_DOCUMENT: return "no document";
	case T30_ERR_FILE: return "cannot write the document";
	case T30_ERR_HOST: return "the host did not go on";
	}
	return "?";
}

} // namespace dsp
