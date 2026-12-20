/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem.h - the modem as a library: D-Modem's modem core (AT
 *               commands, V.42/LAPM, V.42bis) with the open data pumps,
 *               for a program that has the audio itself (an Asterisk
 *               channel, for one)
 *
 *    One struct dmodem per call; the calls can run in different threads
 *    (each modem in one thread at a time).  No signals, no timers of its
 *    own: dmodem_process() keeps the time.
 *
 *    Audio: 16 bit linear at 8000 Hz, any number of samples per call, the
 *    same number in and out (dmodem_create_rate(): at the rate given, for
 *    the wideband mode on a bare pair, AT+MS=VWB, 48000 Hz or more).  For V.90 (the digital modem) the samples go
 *    to the network's G.711 encoder unchanged: give the law in the
 *    configuration (it holds for each call of the modem).
 *
 *    C++: dmodem.hpp wraps this in classes.
 *
 *    DTE: a file descriptor the modem reads its DTE's data and commands
 *    from and writes its responses and received data to: the master of a
 *    pty (pppd on the slave), or one end of a socketpair.  Non-blocking.
 *
 */

#ifndef DMODEM_H
#define DMODEM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DMODEM_RATE     8000

enum dmodem_law { DMODEM_LAW_UNKNOWN, DMODEM_LAW_ULAW, DMODEM_LAW_ALAW };

struct dmodem_config {
	const char *name;       /* for the log */
	int dte_fd;             /* the DTE's end, non-blocking: a pty, a
				   pipe or a stream socket; on Windows a
				   stream SOCKET (portable.h) */
	enum dmodem_law law;
	const char *init;       /* AT commands at the start, as the DTE would
				   send them ("ATE0Q1\r", say), or NULL */
	/* a hook flash of ms on the line (AT+VTS's !), called from
	   dmodem_process(): the program signals it on its call (an RFC 4733
	   event 16, a SIP INFO, an analogue line's loop opened); the modem's
	   audio is silent for as long.  NULL: the line has none, and a
	   +VTS with ! is an ERROR */
	void (*hook_flash)(void *arg, unsigned ms);
	void *hook_flash_arg;
	/* 1: the line is a clear 64 kbit/s digital channel (an ISDN data
	   call, a SIP call in CLEARMODE): the modem runs its clear channel
	   pump (AT+MS=CLEAR) on every call, whatever +MS says, and
	   dmodem_process_g711() takes the channel's octets as they are
	   (law is then A-law, the law that gives every octet back) */
	int clear;
};

enum dmodem_link { DMODEM_IDLE, DMODEM_CONNECTING, DMODEM_ONLINE,
		   DMODEM_HANGUP };

struct dmodem_status {
	enum dmodem_link link;
	int offhook;
	uint32_t tx_rate, rx_rate;      /* bit/s, once online */
	uint32_t tx_pending;            /* DTE bytes not yet sent (or, with
					   V.42, not acknowledged): 0 when
					   all has reached the remote */
	int fax_caller;                 /* a fax machine's CNG, or its V.8
					   CM of a fax call (the modem then
					   silent), came before a
					   connection: hand the call to a
					   dmodem_fax */
	/* who is calling, from what came before a connection (since the
	   last dmodem_listen()): ms of a person's speech, and a calling
	   modem's tone (V.25's CT, V.8's CI, V.8 bis's CRe) heard (1); a
	   program that answers silently first (the modem on hook) tells a
	   person from a modem by them */
	int32_t caller_speech_ms;
	int caller_modem;
};

struct dmodem;

/* once per process, before the first modem */
int  dmodem_init(void);
/* a modem on hook, cfg->init taken as the DTE's first commands; NULL on
   failure.  cfg->dte_fd stays the caller's (destroy does not close it) */
struct dmodem *dmodem_create(const struct dmodem_config *cfg);
/* the same with the line's audio at rate samples a second: DMODEM_RATE,
   9600, or 48000, 96000 or 192000 for the wideband mode (no G.711 then);
   NULL for another rate */
struct dmodem *dmodem_create_rate(const struct dmodem_config *cfg,
				  int32_t rate);
/* hangs up a call still on, frees d (NULL is fine) */
void dmodem_destroy(struct dmodem *d);
/* answer the call now (as ATA); dial (as ATD<number>; -1 if the number
   is too long) */
int  dmodem_answer(struct dmodem *d);
int  dmodem_dial(struct dmodem *d, const char *number);
/* a command line as the DTE would type it ("ATS0=0A", say; the \r
   added), run now; -1 if it is too long.  Its result goes to the DTE
   (none with ATQ1): what it did shows in dmodem_status() */
int  dmodem_command(struct dmodem *d, const char *line);
/* n samples in, n samples out */
void dmodem_process(struct dmodem *d, const int16_t *in, int16_t *out,
		    int32_t n);
/* n frames of channels interleaved samples in and out (a stereo sound
   card): the modem hears the mean of the channels, and its one signal
   goes out on each, as BinModem does on such a card */
void dmodem_process_frames(struct dmodem *d, const int16_t *in,
			   int16_t *out, int32_t n, int channels);
/* the same with the network's G.711 octets (the law of the
   configuration, mu-law if unknown) */
void dmodem_process_g711(struct dmodem *d, const unsigned char *in,
			 unsigned char *out, int32_t n);
/* the line is a clear 64 kbit/s channel from now on (1), or a G.711
   one again (0): as dmodem_config's clear, for a program that learns it
   with each call (the bearer of a PBX's call); before the call's
   dmodem_answer() or dmodem_dial() */
void dmodem_set_clear(struct dmodem *d, int clear);
/* take what the DTE wrote (call it when dte_fd is readable, or with each
   block of samples); returns -1 when the DTE side is closed.  The
   modem reads the DTE's data as commands in command state.  If the
   remote end or the line ends a data call while the DTE sends data,
   the modem discards the DTE's data until the DTE sends nothing for
   100 ms.  To give the modem data only while the call is online, use
   dmodem_status() first (as frontend/pbx/dmodem_bridge.c does) */
int  dmodem_poll_dte(struct dmodem *d);
/* the call's state now, into *s */
void dmodem_status(struct dmodem *d, struct dmodem_status *s);
/* what the modems agreed on, as CONNECT's Modulation:, Protocol: and
   Compression: lines name it (AT+MS's pump names; LAPM, MNP...; V42bis,
   V44, MNP5...): "" for what is not known.  Each string ends in a 0 */
struct dmodem_connection {
	char modulation[24];            /* V34, V90, V92, K56Flex, V32bis... */
	char protocol[16];              /* LAPM, MNP, NONE, X.75, V.120... */
	char compression[16];           /* V42bis, V44, MNP5, NONE... */
};
/* the call's connection now, into *c (all "" before the modems are
   connected) */
void dmodem_connection(struct dmodem *d, struct dmodem_connection *c);
/* hang up (as ATH) */
void dmodem_hangup(struct dmodem *d);
#ifdef DMODEM_DIAG
/* The statistics of the call now, or of the last call, for a program
   that shows them while the call goes on.  "have" tells which measures
   are valid (DMODEM_HAVE_*).  The rates, the line measures and the
   counts are 0 before CONNECT.  "tried" and train_peak tell how far a
   call that did not connect came. */
#define DMODEM_HAVE_SNR         (1u << 0)
#define DMODEM_HAVE_NMSE        (1u << 1)
#define DMODEM_HAVE_RTD         (1u << 2)
#define DMODEM_HAVE_ECHO        (1u << 3)   /* near_echo, far_echo */
#define DMODEM_HAVE_LINE        (1u << 4)   /* sym_*, carrier_* */
#define DMODEM_HAVE_FREQ        (1u << 5)   /* freq_offset */
#define DMODEM_HAVE_TIMING      (1u << 6)   /* timing_offset */
#define DMODEM_HAVE_PCM         (1u << 7)   /* pcm_alaw */
#define DMODEM_HAVE_DIL         (1u << 8)   /* digital_loss, robbed_bits */
#define DMODEM_HAVE_LEVELS      (1u << 9)   /* rx_level, tx_level */
#define DMODEM_HAVE_TRAIN       (1u << 10)  /* train_peak */
#define DMODEM_HAVE_LINK        (1u << 11)  /* the frame counts */
#define DMODEM_HAVE_NOISE       (1u << 12)  /* noise_rx, noise_tx */
struct dmodem_stats {
	int call;                       /* a call started */
	int connected;                  /* the modems connected */
	int ended;                      /* the call is over */
	int fax;                        /* a fax call */
	int caller;                     /* this modem dialled */
	char modulation[24];            /* "" if never connected */
	char protocol[16], compression[16];
	char cause[24];                 /* why it ended; "" while it goes on */
	char tried[96];                 /* the pumps in turn: "V8 V34" */
	uint32_t tx_rate0, rx_rate0;    /* bit/s at CONNECT */
	uint32_t tx_rate, rx_rate;      /* bit/s now, or at the end */
	uint32_t elapsed_ms;            /* since the call started */
	uint32_t online_ms;             /* since CONNECT */
	unsigned have;                  /* DMODEM_HAVE_* */
	float snr;                      /* dB */
	float nmse;                     /* mean squared error / distance^2 */
	int32_t rtd_ms;                 /* round trip delay */
	float near_echo, far_echo;      /* dBm0 */
	float sym_tx, sym_rx;           /* symbols/s (PCM: 8000) */
	float carrier_tx, carrier_rx;   /* Hz (PCM: 0) */
	float freq_offset;              /* Hz */
	float timing_offset;            /* ppm */
	int pcm_alaw;                   /* the network's law: 1 A-law */
	float digital_loss;             /* dB */
	int robbed_bits;                /* bit 0: the first of 6 frames */
	float rx_level, tx_level;       /* dBm0, while online */
	float train_peak;               /* highest level before CONNECT, dBm0 */
	uint32_t retrains_local, retrains_remote;
	uint32_t renegs_local, renegs_remote;
	uint32_t carrier_losses;
	int v8_cm, v8_jm;               /* V.8's CM and JM were exchanged */
	uint32_t tx_chars, rx_chars;    /* DTE characters */
	uint32_t tx_lost;               /* DTE characters that did not fit */
	uint32_t tx_frames, tx_resent;  /* V.42 / MNP frames, and resent */
	uint32_t rx_frames, rx_errors;  /* and received with an error */
	uint32_t timeouts, naks, rx_lost;
	uint64_t symbols_rx;            /* symbols received (estimate) */
	/* the debug line's noise (dmodem_set_noise()), dBm0; -999: none */
	float noise_rx, noise_tx;
};
void dmodem_stats(struct dmodem *d, struct dmodem_stats *s);
/* online: start a retrain now (reneg 0), or a rate renegotiation
   (reneg 1), as ATO1 and ATO3 do; -1 if the modulation cannot */
int dmodem_retrain(struct dmodem *d, int reneg);
/* online: the highest rates to send and to receive at (bit/s, 0: no
   change), then a rate renegotiation to them; -1 if the modulation
   cannot renegotiate */
int dmodem_rate_limit(struct dmodem *d, uint32_t tx, uint32_t rx);
/* white noise added to the line, to test a modem on a noisy line: on
   what this modem hears (rx_dbm0) and on what it sends (tx_dbm0), each
   a level in dBm0, or below -100 for none */
void dmodem_set_noise(struct dmodem *d, float rx_dbm0, float tx_dbm0);
#endif
/* dmodem_status()'s caller_speech_ms and caller_modem from nothing
   again */
void dmodem_listen(struct dmodem *d);
/* a ring of a call to the modem, for a program whose line tells it of
   calls (a PBX's, a CAPI controller's test): RING to the DTE (+CRING
   with AT+CRC=1), and the answer with S0; again for each ring (every 6
   s or so).  first: the call's first ring, its caller's number (NULL:
   withheld) reported after it with AT+VCID=1 */
void dmodem_ring(struct dmodem *d, int first, const char *number);
/* DSVD's (V.70) and ASVD's (V.61) voice: the program's path for the
   voice channel the other modem opens beside the data.  state(arg, 1)
   when the channel opens and (arg, 0) when it closes; mic() gives up to
   n samples (16 bit, 8000 a second) of our speech, how many it had;
   ear() takes n samples of the far end's.  All three are called from
   dmodem_process().  Set it before the call (+DSVD=1 or +ASVD=1 then
   accepts a voice channel); NULL: none, as at the start, and a voice
   channel the other modem asks for is refused */
struct dmodem_voice {
	void (*state)(void *arg, int on);
	int (*mic)(void *arg, int16_t *pcm, int n);
	void (*ear)(void *arg, const int16_t *pcm, int n);
	void *arg;
	/* 1: a DSVD voice channel only when the other modem opens one
	   (V.76 has the answerer open the channels: it would open the
	   voice channel at the start otherwise) */
	int wait;
};
void dmodem_set_voice(struct dmodem *d, const struct dmodem_voice *v);
/* a DSVD call's voice channel closed from our end (state(arg, 0)
   follows), the data going on; nothing on another call (ASVD's voice
   has no closing of its own) */
void dmodem_voice_close(struct dmodem *d);
/* the USRobotics remote feature upgrade (docs/proprietary/x2-upgrade.md) now, in a
   call that is on with V.42 (LAPM): mode 1 reads the remote Courier's
   serial number and feature records, 2 also enables the features in
   enable and disables those in disable (sums of Terbo 4, V.FC 8,
   x2 16; not one in both), as AT+X2UP does at the start of a call.
   The result goes to the DTE as a +X2UP: line.  0 when it started, -1
   when it cannot (no LAPM up, one going on, a value out of range) */
int dmodem_x2up(struct dmodem *d, int mode, int enable, int disable);

/* S-register num set to val (0 to 255) now, in all states of the call,
   also online (ATSnum=val works only in command state).  For example,
   S2 above 127 turns the escape off for the call.  0, or -1 for a
   register the modem does not have or a value out of range */
int dmodem_set_sreg(struct dmodem *d, int num, int val);

/* the log: 0 errors only, higher for more */
void dmodem_set_debug(int level);
/* the log lines go to fn (NULL: stderr); for all the modems, set it
   before the first one */
void dmodem_set_log(void (*fn)(const char *line));

/*
 *    fax calls: a group 3 fax machine (T.30, V.17/V.29/V.27ter, error
 *    correction mode when the other machine has it) that sends a TIFF
 *    file (calling) or receives one (answering), on the audio of the line
 *    or over T.38 (as a T.38 terminal: UDPTL packets, the time going by
 *    told with dmodem_fax_t38_time())
 */

enum dmodem_fax_dir { DMODEM_FAX_RECEIVE, DMODEM_FAX_SEND };

/* dmodem_fax_config's modems */
enum { DMODEM_FAX_V27 = 1, DMODEM_FAX_V29 = 2, DMODEM_FAX_V17 = 4 };

/* T.38's UDPTL error recovery (T38FaxUdpEC) for the packets we send */
enum dmodem_t38_ec { DMODEM_T38_EC_NONE, DMODEM_T38_EC_REDUNDANCY,
		    DMODEM_T38_EC_FEC };

/* T.38's transport (7.1.3, 9): UDPTL on UDP, RTP on UDP (RFC 4612's
   audio/t38), or TPKT on TCP (versions 1 to 3 only) */
enum dmodem_t38_transport { DMODEM_T38_UDPTL, DMODEM_T38_RTP,
			    DMODEM_T38_TPKT };

struct dmodem_fax_config {
	enum dmodem_law law;
	enum dmodem_fax_dir dir;
	const char *file;               /* the TIFF to send, or to write;
					   to send several, their names
					   with & between them (the pages
					   of each in turn) */
	const char *ident;              /* our number (TSI/CSI), 20 chars */
	const char *header;             /* sending: the header line's text
					   (the sender's name) on each
					   black and white page, with the
					   date, ident and the page number;
					   NULL: no header line */
	int32_t max_bps;                /* 14400 if 0 */
	int32_t min_bps;                /* no page below this rate (0:
					   none) */
	int no_ecm;                     /* without error correction mode */
	int modems;                     /* the modems that may carry the
					   pages: of DMODEM_FAX_V27,
					   DMODEM_FAX_V29, DMODEM_FAX_V17
					   (0: all three) */
	/* T.38 instead of audio: our UDPTL packets to t38_send, the other
	   end's by dmodem_fax_t38_rx() */
	int t38;
	int t38_version;                /* T38FaxVersion agreed, 0 to 3 */
	enum dmodem_t38_ec t38_ec;
	int t38_redundancy;             /* the packets before in each (with
					   DMODEM_T38_EC_REDUNDANCY), or in
					   each FEC message (with
					   DMODEM_T38_EC_FEC); 0: 3 */
	int32_t t38_max_datagram;       /* the other end's T38FaxMaxDatagram
					   (0: 400); with t38_ifp the
					   longest IFP packet it takes */
	int t38_ifp;                    /* the packets are IFP packets, not
					   UDPTL (for a program whose UDPTL
					   is its own: Asterisk's channels):
					   t38_ec and t38_redundancy
					   unused, the packets that come in
					   their order */
	void (*t38_send)(void *ctx, const unsigned char *pkt, int32_t len);
	void *t38_ctx;
	/* the transport (DMODEM_T38_UDPTL if 0): with DMODEM_T38_RTP each
	   packet to t38_send is an RTP packet of payload type t38_rtp_pt
	   and synchronisation source t38_rtp_ssrc; with DMODEM_T38_TPKT
	   t38_send has octets for the TCP stream, and dmodem_fax_t38_rx()
	   takes the octets of the stream as they come (t38_ec unused) */
	enum dmodem_t38_transport t38_transport;
	int t38_rtp_pt;
	uint32_t t38_rtp_ssrc;
	/* V.34 half-duplex fax over T.38 (T.38 clause 10), with ECM and
	   t38_version 3: offered (the answerer's v8-ansam, the caller's
	   CM); the other end without it gets V.17 and the others */
	int t38_v34;
	/* T38FaxRateManagement localTCF (method 1) agreed: no TCF goes over
	   T.38 either way, and the receiver answers the DCS with CFR (0:
	   transferredTCF, the TCF over T.38); with DMODEM_T38_TPKT always
	   (T.38 clause 8) */
	int t38_local_tcf;
};

struct dmodem_fax_status {
	int done;                       /* the call is over (its DCN out or
					   in, a hangup, or an error) */
	int ok;                         /* the document went through */
	int pages;                      /* sent or received */
	int32_t bps;
	int fine;
	char remote_ident[21];
	const char *result;             /* how it ended (or "in progress") */
	const char *error;              /* the same as a code: NO_ERROR,
					   RUNNING, NO_FAX, INCOMPATIBLE,
					   TRAINING, NO_RESPONSE, PAGE,
					   HANGUP, DOCUMENT, FILE, HOST */
	const char *phase;
	int ecm;                        /* the call has error correction
					   mode */
	int complete;                   /* the document has gone through
					   (the MCF to its last page): ok,
					   pages and result are final, the
					   received pages are in the file,
					   and the call only ends (the
					   other machine may hang up) */
};

struct dmodem_fax;

/* NULL if the file to send can't be read */
struct dmodem_fax *dmodem_fax_create(const struct dmodem_fax_config *cfg);
/* n samples in, n samples out (16 bit linear, 8000 Hz) */
void dmodem_fax_process(struct dmodem_fax *f, const int16_t *in,
			int16_t *out, int32_t n);
/* the same with G.711 octets (the law of cfg, mu-law if unknown) */
void dmodem_fax_process_g711(struct dmodem_fax *f, const unsigned char *in,
			     unsigned char *out, int32_t n);
/* how the call goes, into *s (done once it has ended) */
void dmodem_fax_status(struct dmodem_fax *f, struct dmodem_fax_status *s);
/* the call went away */
void dmodem_fax_hangup(struct dmodem_fax *f);
/* T.38: a UDPTL packet of len octets that came (with t38_ifp an IFP
   packet, with DMODEM_T38_RTP an RTP packet, with DMODEM_T38_TPKT octets
   of the TCP stream) */
void dmodem_fax_t38_rx(struct dmodem_fax *f, const unsigned char *pkt,
		       int32_t len);
/* T.38: n samples' time (at 8000 Hz) going by: the timers, and the
   packets due by now to t38_send */
void dmodem_fax_t38_time(struct dmodem_fax *f, int32_t n);
/* also closes the received file (none if no page came) */
void dmodem_fax_destroy(struct dmodem_fax *f);

/*
 *    fax gateway (T.38 clause 6): a fax machine on the audio of one call
 *    leg, a T.38 end (a T.38 fax machine, or a gateway) on the other.  The
 *    gateway demodulates the audio into T.38 packets and modulates the
 *    T.38 packets onto the audio.  The two fax machines do T.30 between
 *    them; the gateway reads their frames for the status
 */

struct dmodem_faxgw_config {
	enum dmodem_law law;            /* of dmodem_faxgw_process_g711() */
	/* T.38, as dmodem_fax_config has it */
	int t38_version;
	enum dmodem_t38_ec t38_ec;
	int t38_redundancy;
	int32_t t38_max_datagram;
	int t38_ifp;
	void (*t38_send)(void *ctx, const unsigned char *pkt, int32_t len);
	void *t38_ctx;
	/* limits put into the DIS and the DTC that go through */
	int no_ecm;                     /* no error correction mode */
	int32_t max_bps;                /* 9600: no V.17; 4800: V.27ter
					   only (0: no limit) */
};

struct dmodem_faxgw_status {
	int fax;                        /* T.30 frames went through */
	int done;                       /* a DCN went through */
	int pages;                      /* pages the receiver confirmed */
	int32_t bps;                    /* the rate of the last DCS */
	int ecm;                        /* with error correction mode */
	int audio_sends;                /* the fax machine on the audio
					   sends the pages */
	char audio_ident[21];           /* its TSI or CSI */
	char t38_ident[21];             /* the T.38 end's */
	int32_t underruns;              /* T.4 bits late from T.38 */
};

struct dmodem_faxgw;

/* NULL if there is no memory */
struct dmodem_faxgw *dmodem_faxgw_create(const struct dmodem_faxgw_config *cfg);
/* n samples of the audio leg in, n out (16 bit linear, 8000 Hz); the
   time goes by with them, and the packets due go to t38_send */
void dmodem_faxgw_process(struct dmodem_faxgw *g, const int16_t *in,
			  int16_t *out, int32_t n);
/* the same with G.711 octets (the law of cfg) */
void dmodem_faxgw_process_g711(struct dmodem_faxgw *g,
			       const unsigned char *in, unsigned char *out,
			       int32_t n);
/* a UDPTL packet of len octets from the T.38 leg (with t38_ifp an IFP
   packet) */
void dmodem_faxgw_t38_rx(struct dmodem_faxgw *g, const unsigned char *pkt,
			 int32_t len);
/* how the call goes, into *s */
void dmodem_faxgw_status(struct dmodem_faxgw *g, struct dmodem_faxgw_status *s);
void dmodem_faxgw_destroy(struct dmodem_faxgw *g);

/*
 *    fax detection: a fax machine's calling tone (CNG, 1100 Hz) on a
 *    call's audio, as the answerer hears it
 */

struct dmodem_faxdetect;

/* the octets of dmodem_faxdetect_process_g711() in law (mu-law if
   unknown); NULL if there is no memory */
struct dmodem_faxdetect *dmodem_faxdetect_create(enum dmodem_law law);
/* n samples of the caller (16 bit linear, 8000 Hz): 1 once a fax
   machine's CNG has been heard (a burst, or 400 ms of the tone), else 0 */
int dmodem_faxdetect_process(struct dmodem_faxdetect *d, const int16_t *in,
			     int32_t n);
/* the same with G.711 octets */
int dmodem_faxdetect_process_g711(struct dmodem_faxdetect *d,
				  const unsigned char *in, int32_t n);
void dmodem_faxdetect_destroy(struct dmodem_faxdetect *d);

#ifdef __cplusplus
}
#endif

#endif
