/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t30.h - a fax machine: the ITU-T T.30 procedure for group 3 fax on
 *            the fax modulations of fax_modems.cpp, with the pages in
 *            T.4 coding (t4.h)
 *
 *    The calling machine sends the document, the answering one receives
 *    it (no polling), with error correction mode (T.30 Annex A) when both
 *    have it; on V.34 half-duplex (T.30 Annex F) when both have that.
 *    With ECM a document may carry binary files too (T.434, T.30
 *    Appendix V), and colour pages go in T.42, T.43 or T.44.
 *
 */

#ifndef __T30_H__
#define __T30_H__


#include "dm_types.h"
#include "t4.h"
#include "t38.h"

struct modem;

namespace dsp {

/* how a fax call ended */
enum t30_result {
	T30_RUNNING,
	T30_OK,                 /* the whole document went through */
	T30_ERR_NO_FAX,         /* no fax machine answered or called */
	T30_ERR_INCOMPATIBLE,   /* nothing in common to do it with */
	T30_ERR_TRAINING,       /* not even the lowest rate trained */
	T30_ERR_NO_RESPONSE,    /* the remote stopped answering */
	T30_ERR_PAGE,           /* a page failed every time it was sent */
	T30_ERR_HANGUP,         /* the remote hung up (DCN) too soon */
	T30_ERR_DOCUMENT,       /* nothing to send: no file, no pages */
	T30_ERR_FILE,           /* the received document can't be written */
	T30_ERR_HOST,           /* its host (t30_config's host) did not go
				   on in time */
};

/* what a machine paced by its host (t30_config's host) tells it, by
   event(ctx, ev, arg) */
enum t30_event {
	T30_EV_DIS,             /* calling: the DIS came (t30_status has
				   what it offers), or answering and polled:
				   the DTC; it waits to send the DCS
				   (T30_WAIT_DCS; a caller may poll instead,
				   t30_poll()) */
	T30_EV_TRAINED,         /* the CFR: sending, it came; receiving, it
				   went out */
	T30_EV_POST,            /* receiving: a page came whole
				   (page_received() had it); arg the command
				   after it, 0 MPS, 1 EOM, 2 EOP; with
				   interrupts, 3 PRI-MPS, 4 PRI-EOM, 5
				   PRI-EOP: the machine waits
				   (T30_WAIT_RESPONSE) */
	T30_EV_PAGE_SENT,       /* sending: the receiver confirmed a page
				   (MCF); arg the command after it, as for
				   T30_EV_POST */
	T30_EV_INTERRUPT,       /* a procedure interrupt was agreed (T.30
				   5.3.6.1.6, .7): the machine stops
				   (T30_WAIT_RESUME); arg 1 after PIP (the
				   page good), 2 after PIN */
};

/* what a machine paced by its host waits for, until t30_resume() */
enum t30_wait {
	T30_WAIT_NONE,
	T30_WAIT_DCS,           /* to send the DCS (t30_session() first) */
	T30_WAIT_PAGE,          /* the page: next_page() said 2, not yet */
	T30_WAIT_POST,          /* the command after the page: post_page()
				   said -1, not yet */
	T30_WAIT_RESPONSE,      /* receiving, after a PRI-Q (or, with
				   hold_post, each post-page command):
				   t30_interrupt() for PIP or PIN, else MCF
				   or RTN; T3 (8 s) at most, then MCF or
				   RTN */
	T30_WAIT_RESUME,        /* the procedure interrupt: t30_restart() or
				   t30_abort() */
};

/* a result as text, for the log */
const char *t30_result_text(enum t30_result r);

/* a half-duplex modem for T.30 Annex F (V.34's clause 12: t30_v34()),
   which has the line from V.8 on: the control channel for the frames,
   the primary channel for the ECM blocks.  Its host (the machine): */
struct t30_hdx_host {
	void *ctx;
	/* the next bit to send on the control channel (primary 0) or the
	   primary channel; -1 there ends it */
	s16 (*get_bit)(void *ctx, s16 primary);
	void (*put_bit)(void *ctx, s16 primary, s16 bit);
	void (*event)(void *ctx, s16 ev);       /* enum t30_hdx_event */
};

enum t30_hdx_event {
	T30_HDX_CC_UP,          /* the control channel carries data */
	T30_HDX_PRIMARY_UP,     /* the primary channel does */
	T30_HDX_PRIMARY_DOWN,   /* and has stopped */
};

struct t30_hdx_ops {
	/* calling or answering on modem (t30_config's), at srate; sending:
	   the caller's V.8 says it sends (else it polls).  NULL when it
	   can't start */
	void *(*create)(struct modem *modem, s16 caller, s16 sending,
			s32 srate, const struct t30_hdx_host *h);
	/* n samples in and out: 0, or -1 when it failed (V.8 found no
	   V.34 half-duplex fax, or the line went) */
	s16 (*process)(void *m, const s16 *in, s16 *out, s32 n);
	/* the source: the primary channel, until its get_bit() says -1 */
	void (*primary)(void *m);
	s16 (*on)(void *m);             /* V.8 chose it */
	s16 (*source)(void *m);         /* we send the primary channel */
	s32 (*rate)(void *m);           /* the primary channel's bit/s */
	void (*free)(void *m);
};

/* V.34 half-duplex (v34.h) for t30_config's v34 */
const struct t30_hdx_ops *t30_v34(void);

/* t30_config's modems */
enum { T30_MODEM_V27 = 1, T30_MODEM_V29 = 2, T30_MODEM_V17 = 4 };

/* the longest FIF of a non-standard frame that we send or keep (T.32
   8.5.1.6) */
#define T30_NSF_MAX     90

struct t30_config {
	s16 sending;            /* calls and sends; else answers and
				   receives */
	const char *ident;      /* our identity (TSI/CSI), up to 20 of
				   0-9 + and space */
	s32 max_bps;            /* 14400 (V.17), 9600 (V.29), 4800 (V.27) */
	s32 min_bps;            /* no page below this rate: sending, no
				   step down past it; receiving, a DCS
				   below it ends the call (0: none) */
	u16 modems;             /* the modems that may carry pages: of
				   T30_MODEM_V27, T30_MODEM_V29 and
				   T30_MODEM_V17 (0: all three) */
	s16 ecm;                /* offer and take error correction mode */
	s32 srate;              /* sample rate of the audio (8000) */
	/* sending: the next page, 1; no more, 0.  A page with file is a
	   binary file (with ECM and the remote's BFT; t434_encode()) */
	s16  (*next_page)(void *ctx, T4Page *page);
	/* receiving: a page that came; it stays the caller's to free.  One
	   with file is a binary file, a whole BINARY-DATA message
	   (t434_decode()) */
	void (*page_received)(void *ctx, T4Page *page);
	void *ctx;
	/* T.38 instead of audio: what would go out on the line as IFP
	   packets to t38_tx (paced as the line would have them, by
	   t30_t38_time()), what comes by t30_t38_rx() */
	s16 t38;
	void (*t38_tx)(void *ctx, const struct t38_ifp *p);
	s32 t38_max_data;       /* data octets in a packet (0: 300) */
	/* T.38's data rate management method 1 (localTCF, T.38 clause
	   8): no TCF over T.38, each gateway trains its own line.
	   Sending, the DCS goes without a TCF; receiving, a DCS has its
	   CFR at once.  Else method 2 (transferredTCF) */
	s16 t38_local_tcf;
	/* paced by its host (a class 2 modem: fax_class2.cpp), which has
	   the pages one at a time as its DTE gives them: sending, the
	   machine waits after the DIS to send the DCS, for each page
	   (next_page() may say 2: not yet) and for the command after it
	   (post_page()), until t30_resume(); no first page at the start.
	   It tells the host how the call goes by event() (both ways) */
	s16 host;
	s16 fine;               /* host, sending: the pages in fine
				   resolution (the remote's DIS permitting) */
	/* host, sending: the command after the page, 0 MPS, 1 EOM, 2 EOP,
	   -1 not yet (it may be asked again for the same page) */
	s16 (*post_page)(void *ctx);
	void (*event)(void *ctx, s16 ev, s16 arg);      /* enum t30_event */
	/* host, answering: a document to be polled (DIS bit 9); a DTC then
	   makes it the sender, as a caller after the DIS (T30_EV_DIS) */
	s16 polled;
	const char *poll_ident; /* our CIG when we poll (NULL: ident) */
	/* T.30 5.3.6.2.8 to 11 (20 characters at most; NULL or "": none):
	   sending, SUB with the DCS if the DIS has bit 49 and SID (pwd) if
	   it has bit 50; polling, SEP with the DTC if the DIS has bit 47
	   and PWD if it has bit 50 */
	const char *sub;        /* subaddress */
	const char *sep;        /* selective polling: subaddress or
				   document */
	const char *pwd;        /* password */
	/* the ones we take (T.32 +FAP): bits 49, 47 and 50 of our DIS and
	   DTC; received, in t30_status */
	s16 take_sub, take_sep, take_pwd;
	/* T.32 +FIE: take the remote's procedure interrupts (PRI-Q, and PIP
	   or PIN to our post-page command): T30_EV_POST's 3 to 5 and
	   T30_EV_INTERRUPT; else they are MPS, EOM, EOP, MCF and RTN */
	s16 interrupts;
	/* T.32 8.3.4.8: receiving, wait for the host (T30_WAIT_RESPONSE,
	   T3 at most) after each post-page command of a good page, so that
	   it can ask for a procedure interrupt for that page */
	s16 hold_post;
	/* T.30 5.3.6.2.4, T.32 +FNS: the FIF of a non-standard frame
	   (the T.35 country code first, T30_NSF_MAX octets at most): NSF
	   with our DIS, NSC with our DTC, NSS with our DCS (nsf_len 0:
	   none) */
	const unsigned char *nsf;
	s16 nsf_len;
	/* V.34 half-duplex (T.30 Annex F) offered by V.8, with ECM only
	   (NULL: none; not on T.38): ANSam for CED, CM for CNG; a remote
	   without it gets V.21 and the fax modulations */
	const struct t30_hdx_ops *v34;
	s16 v34_poll;           /* calling: V.8 says we poll (t30_poll()
				   after the DIS) */
	s16 t38_v34;            /* T.38 (version 3 and later), with ECM:
				   V.34 half-duplex over T.38 (T.38
				   clause 10, t38_v34_create()) offered
				   as v34 is on audio */
	struct modem *modem;    /* the core's, for the V.34 modem (its S
				   registers and settings; NULL: none) */
	s16 no_t85;             /* with ECM, offer and use only MH and MR,
				   not T.85 (JBIG) */
	s16 mh_only;            /* send the pages in MH: not in MR, nor in
				   MMR (T.6) with ECM */
	s16 no_unc;             /* send no rows in the uncompressed mode
				   (T.4 Table 5), though the remote takes
				   them */
	s16 wide;               /* 1: offer B4 and A3 (DIS bits 17, 18:
				   0 1), 2: B4 only (1 0); and send pages
				   of those widths (TiffIn's wide) at their
				   width if the remote takes it */
	s16 duplex;             /* double-sided pages (T.30 bits 113, 114,
				   Notes 66 to 68): receiving, 1 offer the
				   alternate mode, 2 both modes; sending,
				   the pages come (next_page()) 1 front,
				   back, front ... (alternate), 2 all the
				   fronts, then all the backs
				   (continuous), and the DCS says so when
				   the DIS has that mode */
	s16 rec_length;         /* the length offered (DIS bits 19, 20):
				   0 unlimited, 1 A4, 2 A4 and B4 */
	s16 no_colour;          /* with ECM, offer and send no colour or
				   grey-scale pages in T.42 (JPEG) */
	s16 jpeg_bits;          /* the JPEG pages' bits a component: 12
				   when the remote takes them (DIS bit
				   71), else 8 (0: 8) */
	s16 jpeg_ycc;           /* send the JPEG pages in sYCC (T.30
				   Annex K, T.4 Annex I) when the remote
				   takes them (DIS bit 127) */
	s16 no_t43;             /* ... nor in T.43 (lossless JBIG), only
				   in T.42 */
	s16 no_mrc;             /* ... nor in T.44 (mixed raster content:
				   text sharp over a JPEG) */
	s16 mrcbw;              /* send black and white pages in T.44 too
				   (MRCbw, T.4 H.5.5: the mask alone) when
				   the remote takes them (DIS bit 115) */
	s16 mrc_max;            /* the highest T.44 mode to offer and send
				   in: 1 to 4 (0: 4) */
	s16 mrc_ycc;            /* send the T.44 pages with their image
				   layers in ITU-YCC when the remote
				   takes them (DIS bit 119), else in
				   CIELAB */
	s16 mrc_jbig2;          /* T.44 mode 4: the lossy and other JBIG2
				   coding of the masks, T30_JBIG2_* (0:
				   lossless symbol coding only) */
	s16 bft;                /* with ECM, offer and send binary files
				   (T.434: a T4Page with file, which
				   page_received() then takes too); one
				   the remote can't take is left out */
};

/* t30_config's mrc_jbig2 */
#define T30_JBIG2_MATCH    0x01 /* symbol matching (pattern matching and
				   substitution): lossy */
#define T30_JBIG2_REFINE   0x02 /* symbol matching, and each symbol
				   refined to its exact bitmap: lossless,
				   but not in T.89 profiles 1 to 3 (the
				   remote must decode T.88 refinement) */
#define T30_JBIG2_HALFTONE 0x04 /* dithered areas as halftone regions
				   (T.89 profile 2) */

struct t30_status {
	enum t30_result result; /* as soon as it is known: a DCN may still
				   be going out */
	s16 done;               /* the call is over (the DCN out, or in) */
	s16 complete;           /* the document has gone through (the MCF
				   to its EOP sent or received): the
				   result is OK however the call ends */
	s16 pages;              /* sent or received */
	s32 bps;                /* the rate of the pages */
	s16 fine;
	s16 ecm;                /* the call has error correction mode */
	s16 mr;                 /* its pages in MR (T.4 two dimensional) */
	s16 unc;                /* ... with rows in the uncompressed mode
				   (T.4 Table 5) where shorter */
	s16 width;              /* ... their width: T4_WIDTH, or B4 or A3
				   (T4_WIDTH_B4, T4_WIDTH_A3) */
	s16 length;             /* ... their length: 0 A4 (297 mm), 1 B4
				   (364 mm), 2 unlimited */
	s16 duplex;             /* ... double-sided, as the DCS says: 0
				   no, 1 alternate, 2 continuous mode */
	s16 mmr;                /* ... in MMR (T.6), with ECM */
	s16 t85;                /* its pages in T.85 (JBIG) */
	s16 jpeg;               /* in T.42 (JPEG): 1 grey, 2 colour */
	s16 jpeg_bits;          /* ... 8 or 12 bits a component */
	s16 jpeg_ycc;           /* ... in sYCC (T.30 Annex K) */
	s16 t43;                /* in T.43 (JBIG): 1 grey, 2 colour */
	s16 mrc;                /* in T.44 (MRC): 1 grey, 2 colour, 3
				   black and white (MRCbw) */
	s16 mrc_mode;           /* ... its T.44 mode (1 to 4) */
	s16 mrc_ycc;            /* ... its image layers in YCC (bit 119) */
	s16 bft;                /* the page is a binary file (T.434) */
	s16 files;              /* binary files sent or received (not in
				   pages) */
	s16 files_left_out;     /* sending: files the remote could not
				   take (no BFT, or no ECM) */
	char remote_ident[21];
	const char *phase;      /* what it is doing, for the log */
	s16 waiting;            /* enum t30_wait */
	/* sending: what the remote's DIS offers, its fastest rate (0: no
	   DIS yet) */
	s32 remote_bps;
	s16 remote_fine, remote_ecm;
	s16 remote_width;       /* the widest page it takes (pels) */
	s16 remote_length;      /* ... the longest: 0 A4, 1 B4, 2
				   unlimited (DIS bits 19, 20) */
	s16 remote_poll;        /* it has a document to be polled */
	/* received (if we take them, t30_config's take_*): SUB, SEP, and
	   PWD or SID, in reading order ("": none) */
	char remote_sub[21], remote_sep[21], remote_pwd[21];
	/* the last NSF, NSS and NSC received: their FIF in the order
	   received (len 0: none) */
	unsigned char remote_nsf[T30_NSF_MAX], remote_nss[T30_NSF_MAX],
		remote_nsc[T30_NSF_MAX];
	s16 remote_nsf_len, remote_nss_len, remote_nsc_len;
	s16 sending;            /* it sends now (a poller receives, the
				   polled sends) */
	s16 v34;                /* on V.34 half-duplex (bps its rate) */
	s16 interrupt;          /* a procedure interrupt: 1 agreed after
				   PIP, 2 after PIN, 3 our PIP or PIN ended
				   with DCN; 0 none */
};

struct T30;

/* a fax machine for one call (cfg is copied); NULL when out of memory */
T30 *t30_create(const struct t30_config *cfg);
/* free it, and the pages it still holds */
void t30_free(T30 *t);
/* audio: n samples in and n out, 16 bit linear */
void t30_process(T30 *t, const s16 *in, s16 *out, s32 n);
/* T.38: n samples' time going by (at srate): the timers, and the
   packets that are due */
void t30_t38_time(T30 *t, s32 n);
/* T.38: an IFP packet that came */
void t30_t38_rx(T30 *t, const struct t38_ifp *p);
/* T.38: an IFP packet lost (UDPTL had it neither itself nor in the
   redundancy of a later one) */
void t30_t38_lost(T30 *t);
/* how the call goes (or went) */
void t30_get_status(T30 *t, struct t30_status *s);
/* the far end hung up */
void t30_hangup(T30 *t);
/* host: what it waits for (t30_status' waiting) is there: on it goes */
void t30_resume(T30 *t);
/* host, calling, at T30_WAIT_DCS: poll instead (CIG and DTC), and
   receive what the remote sends.  0, or -1 if it has nothing to be
   polled (or the machine is not there) */
s16 t30_poll(T30 *t);
/* host, sending: the session of the next DCS (before the t30_resume()
   of T30_WAIT_DCS): fine resolution, the fastest rate, error correction
   mode, the page width (pels: narrower if the remote or wide does not
   take it) */
void t30_session(T30 *t, s16 fine, s32 max_bps, s16 ecm,
		 s16 width = T4_WIDTH);
/* host: a procedure interrupt (T.30 5.3.6.1.6, .7; with ECM, A.6):
   sending, the next post-page command is PRI-MPS, PRI-EOM or PRI-EOP
   (PPS-PRI-Q); receiving, the next response is PIP or PIN (at
   T30_WAIT_RESPONSE: to the command that came); pin: PIN, also for a
   good page */
void t30_interrupt(T30 *t, s16 pin = 0);
/* host, at T30_WAIT_RESUME after a procedure interrupt: phase B again
   (T.32 8.3.1.2, 8.3.2.4): answer, our DIS and then the DCS or DTC;
   else as the caller, the remote's DIS */
void t30_restart(T30 *t, s16 answer);
/* host: the FIF of our next NSF, NSC or NSS (len octets at d, cut to
   T30_NSF_MAX; 0: none), as t30_config's nsf; the machine keeps a copy */
void t30_set_nsf(T30 *t, const unsigned char *d, s16 len);
/* the line becomes T.38 (on; its packets to t38_tx, max_data octets
   of data in one, 0: 300; local_tcf as t30_config's t38_local_tcf) or
   the audio again: what was going out starts over on it, the receivers
   go on there */
void t30_set_t38(T30 *t, s16 on, s32 max_data, s16 local_tcf);
/* host: the call ended by it, with a DCN (T30_ERR_HOST) unless it is
   over */
void t30_abort(T30 *t);

} // namespace dsp

#endif /* __T30_H__ */
