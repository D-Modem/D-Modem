/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_k56.h - K56flex in the V.34 pump (dp_v34.cpp).  The digital
 *                modem (the answerer): phase 1 V.8bis (its CRe, as a
 *                Rockwell server sends it, or MRe; CRd, CL, MS and
 *                ACK(1)) before V.8; phase 2 V.34's, our
 *                INFO1a marked as K56flex's.  Phases 3 and 4: our PCM
 *                training (K56Train) down, the caller's V.34 signals up
 *                (S, S-bar, PP, TRN, J; J', TRN, MP, MP', E), then the
 *                data: K56Enc's frames down, V.34 up.  The analogue
 *                modem (the caller), the other way round: CRd and MS
 *                to the digital modem's CRe or MRe and CL, INFO1c marked, the
 *                PCM receiver (K56Rx) on its training and data.
 *                Included by dp_v34.cpp only, after its states and
 *                BitQ.  See docs/dsp/k56flex-details.md.
 *
 */

#ifndef V34_K56_H
#define V34_K56_H


/* V.8bis messages (7/V.8bis): the message type in octet 0's low 4 bits */
enum { K8_MSG_MS = 1, K8_MSG_CL = 2, K8_MSG_ACK1 = 4 };

/* the use of HdlcTx / HdlcRx (fax_hdlc.h): phase 1's V.8bis messages */
struct HdlcK8 {};

/* the K56flex part of the pump */
template <class P>
struct V34K56 : HdlcTx<V34K56<P>, 64, HdlcK8>, HdlcRx<V34K56<P>, 64, HdlcK8> {
	s16 k56;                /* offer K56flex (V.8bis before V.8) */
	s16 k56_on;             /* K56flex agreed (our ACK(1) to its MS) */
	/* the MS's K56flex block has 7 octets, as SM56's: our TRN2A then
	   starts + - - + (SM56's sync); with any other block (a Rockwell
	   client's 9 octets) it is the standard one, scrambled ones from
	   its first symbol, which a client that trains on TRN2A's known
	   signs needs */
	s16 k56_ms7;
	s16 k8_tried;           /* V.8bis done (or given up) this call */
	/* the V.8bis tones we send (CRe or MRe), and the remote's (CRd) */
	Osc k8_o1, k8_o2;
	f32 k8_a1, k8_a2;
	/* the gain on our CRe or MRe (a test: DSP_K56_MRE_DB=<dB>, -12
	   to +12; issue #119) */
	f32 k8_mre_gain;
	/* our initiating signal's segment 2: 400 Hz (CRe, the default)
	   or 650 Hz (MRe, DSP_K56_MRE=1) */
	s16 k8_seg2;
	/* the answerer: 1529, 2225, 1900 Hz (CRd); the caller: 1375,
	   2002, 650, 400 Hz (MRe or CRe) */
	Goertzel k8_g[4];
	s16 k8_dual;            /* CRd's dual tone blocks in a row */
	s16 k8_crd;             /* its dual tone heard */
	s32 k8_crd_end;         /* when it ended (count) */
	/* V.8bis messages in (the responder's, on V.21's channel 2):
	   HDLC frames */
	FskDemod k8_rx;
	unsigned char k8_msg[64];       /* the last good frame (no FCS) */
	s16 k8_msg_n;
	s16 k8_ev;              /* a good frame came */
	/* the message k8_frame() is framing (HdlcTx's next frame) */
	const unsigned char *k8_tx;
	s16 k8_tx_n;

	/* phases 3 and 4, and the data */
	K56Train k56t;
	K56Enc k56e;
	unsigned char k56_codes[8];
	s16 k56_fpos;           /* the next code of k56_codes */
	s32 k56_frames;         /* data frames sent (the first B1's ones) */
	s16 k56_down;           /* the downstream rate (1: 32000 bit/s ..
				   13: 56000) */
	s16 k56_up;             /* the upstream's, N * 2400 */
	s16 k56_mp_in;          /* the caller's MP is in */
	s32 k56_t0;             /* when the state began (total) */
	s16 k56_pad;            /* the caller's J: the pad (0, 1: 3 dB,
				   2: 6 dB) */
	unsigned char k56_rob;  /* and its robbed symbols in 6 (bit k:
				   symbol k from TRN1B's start) */
	/* rate renegotiation, both ends: the digital modem 1 (R at the
	   next frame), 2 (R sent); the analogue modem 1 (ours, or our
	   answer to its R).  Test: DSP_K56_RENEG=<ms>[:<rate>][a|c], one
	   that far into the data mode (the analogue modem asks for at
	   most rate: 1 32000 .. 13 56000) */
	s16 k56_reneg;
	s32 k56_rn_at;
	s16 k56_rn_to;
	s16 k56_rn_test;
	/* the analogue modem's watch on the data's error, as SM56's
	   SC_A56_Data_setRtrnOrRnego: its mean every 500 ms (sum, n);
	   checks in a row above the retrain limit (bad) and above the
	   rate down / below the rate up limits (cnt: up -, down +);
	   renegotiations down; the rate we went down to (not up again
	   from it); the most our next MP asks for */
	f64 k56_em;
	s32 k56_em_n;
	s16 k56_rn_bad, k56_rn_cnt, k56_rn_downs, k56_rn_from, k56_rn_cap;

	/* the analogue modem (calling): K56flex offered (+MS=K56 on an
	   analogue line at 9600 Hz; DSP_K56A=0 leaves it out), agreed
	   (the digital modem's ACK(1) to our MS), the line into k56rx */
	s16 k56c;
	s16 k56c_on;
	/* the analogue modem knows its law (the line's codec or
	   DSP_G711): its INFO1c says it, and it takes K56flex in that law
	   only.  Else it says mu-law and takes the digital modem's */
	s16 k56c_law;
	s16 k56_rx;
	K56Rx k56rx;
	s32 k56_quiet;          /* data mode samples without the signal */
	s32 k8_ans;             /* ANSam's samples after V.8bis */

	void k8_init();
	void k8_mre_start();
	s16 k56_start();
	s16 k56_step(s32 c);
	s16 k56_sample();
	void k56_make_mp();
	s16 k56_data_setup();
	void k8_frame(BitQ *q, const unsigned char *o, s16 n);
	s16 hdlc_tx_next(HdlcK8, unsigned char *buf, s16 max);
	void hdlc_rx_frame(HdlcK8, const unsigned char *d, s16 len,
			   bool whole);
	f32 k8_tx_sample();
	void k8_rx_sample(f32 x);
	bool k8_ms_k56() const;
	bool k8_msg_k56(s16 type) const;
	s16 k8_step(s32 c);
	s16 k56c_start();
	s16 k56c_step(s32 c);
	s16 k56c_data_setup();
	void k56_reneg_start(const char *why, bool remote);
	void k56c_reneg(const char *why, s16 cap, bool remote);
	void k56c_mp();
	s16 k56c_watch();
	s16 k56_fail(const char *why);
	s32 k56_info1c() const;
	bool k56_info1c_ok(s16 fo) const;
	bool k56_info1a_ok(s16 fo);
};

/* our CL (the capabilities list): K56flex's non-standard block, as the
   SM56 client's own with 0x40 in its last octet (the digital modem) and
   0x80 there too: the octet is the block's last.  (Conexant's HCF
   controller reads two more octets after a 7th octet without 0x80, so
   it refuses a CL that has none; SM56 takes either.  Issue #119,
   docs/dsp/v8bis-details.md) */
static constexpr unsigned char k8_cl[] = {
	0x12, 0xc9, 0x80, 0x80, 0x80,
	0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0xe1 };
static_assert(k8_cl[sizeof(k8_cl) - 1] & 0x80,
	      "the CL's K56flex block ends at its 7th octet");
/* the analogue modem's MS: the SM56 client's.  Its last octet is the
   version octet; k8_ms_from() puts the CL's there, as SM56 does */
static const unsigned char k8_ms[] = {
	0x11, 0xc9, 0x80, 0x80, 0x80,
	0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0x21 };
/* the MS of a Rockwell client (RCV56DPF) in a recorded K56flex call:
   a 9-octet K56flex block that selects version 2.  A test: with
   DSP_K56_MS9=1 our client sends it in place of k8_ms, as a client
   that is not SM56 does */
static const unsigned char k8_ms9[] = {
	0x11, 0xc9, 0x80, 0x80, 0x81, 0xc2, 0x09, 0xb5, 0x02, 0x00, 0x94,
	0x81, 0x81, 0x02, 0x47, 0x85 };
/* the index of the version octet in k8_ms */
static constexpr s16 K8_MS_VER = 12;

/* our MS (n octets of k8_ms) into ms, to the CL's version octet ver:
   SM56 echoes it without 0x40 (the digital modem) and 0x80 (the
   delimiter of the HCF controller).  Thus the CL of a server that offers
   versions 1 and 2 (0x43, libv90modem) gets 0x03, not version 1 alone
   (0x21), and D-Modem's CL (0xe1) gets 0x21 as before (issue #246) */
static inline void k8_ms_from(unsigned char ver, unsigned char *ms)
{
	memcpy(ms, k8_ms, sizeof(k8_ms));
	ms[K8_MS_VER] = static_cast<unsigned char>(ver & 0x3f);
}

/* for a new call */
template <class P>
void V34K56<P>::k8_init()
{
	P &self = static_cast<P &>(*this);
	k56_on = 0;
	k56_ms7 = 0;
	k8_mre_gain = 1;
	k8_seg2 = 400;
	k8_dual = k8_crd = 0;
	k8_crd_end = 0;
	if (self.caller) {
		/* MRe's or CRe's tones; the CL and ACK on V.21's channel 1 */
		k8_g[0].init(1375, 96, self.srate);
		k8_g[1].init(2002, 96, self.srate);
		k8_g[2].init(650, 96, self.srate);
		k8_g[3].init(400, 96, self.srate);
		k8_rx.init(980, 1180, 300, self.srate);
	} else {
		k8_g[0].init(1529, 96, self.srate);
		k8_g[1].init(2225, 96, self.srate);
		k8_g[2].init(1900, 96, self.srate);
		k8_rx.init(1650, 1850, 300, self.srate);
	}
	k56c_on = k56_rx = 0;
	this->hdlc_rx_reset();
	k8_msg_n = 0;
	k8_ev = 0;
}

/* the start of our initiating signal (the digital modem): segment 1's
   tones, at the level of the SM56 tests (about -20.6 dBm0, the two
   tones together).  The signal is CRe (segment 2 at 400 Hz), as the
   Rockwell server of a recorded K56flex call sends it; DSP_K56_MRE=1
   sends MRe (650 Hz) in its place.  DSP_K56_MRE_DB=<dB> changes the
   level of the two segments, for a test with a caller that does not
   hear the signal (issue #119) */
template <class P>
void V34K56<P>::k8_mre_start()
{
	P &self = static_cast<P &>(*this);
	f64 db = env_double("DSP_K56_MRE_DB", 0);
	if (db < -12)
		db = -12;
	if (db > 12)
		db = 12;
	k8_mre_gain = static_cast<f32>(std::pow(10.0, db / 20));
	k8_seg2 = env_int("DSP_K56_MRE", 0) ? 650 : 400;
	k8_o1.set_freq(1375, self.srate);
	k8_o2.set_freq(2002, self.srate);
	k8_a1 = k8_a2 = V34_TONE_AMP / 2 * k8_mre_gain;
	DSP_DBG("v34: V.8bis %s %+.1f dB\n", k8_seg2 == 400 ? "CRe" :
		"MRe", db);
}

/* an HDLC frame of n octets into q (7.1/V.8bis): ones, three flags,
   the frame (HdlcTx: its octets least significant bit first, a zero
   stuffed after five ones, the FCS), two flags */
template <class P>
void V34K56<P>::k8_frame(BitQ *q, const unsigned char *o, s16 n)
{
	s16 bit;
	q->reset();
	q->put(0xFFFFFFFF, 32);
	k8_tx = o;
	k8_tx_n = n;
	this->hdlc_tx_start(3 * 8, 2 * 8);
	while ((bit = this->hdlc_tx_bit()) != FAX_BIT_END)
		q->put(static_cast<u32>(bit), 1);
}

/* (HdlcTx) k8_frame()'s message, once */
template <class P>
s16 V34K56<P>::hdlc_tx_next(HdlcK8, unsigned char *buf, s16 max)
{
	s16 n = k8_tx_n;
	if (!k8_tx || n > max)
		return -1;
	memcpy(buf, k8_tx, n);
	k8_tx = nullptr;
	return n;
}

/* (HdlcRx) the octets before a flag on V.21's channel 2: a message, of
   one octet at least, when its FCS is good */
template <class P>
void V34K56<P>::hdlc_rx_frame(HdlcK8, const unsigned char *d, s16 len,
			      bool whole)
{
	if (!whole || len < 3 || hdlc_fcs(d, len) != HDLC_FCS_GOOD)
		return;
	k8_msg_n = static_cast<s16>(len - 2);
	memcpy(k8_msg, d, k8_msg_n);
	k8_ev = 1;
}

/* CRe's or MRe's tones (and silence) */
template <class P>
f32 V34K56<P>::k8_tx_sample()
{
	return k8_a1 * k8_o1.next() + k8_a2 * k8_o2.next();
}

/* a line sample in phase 1's V.8bis */
template <class P>
void V34K56<P>::k8_rx_sample(f32 x)
{
	P &self = static_cast<P &>(*this);
	s16 bit = k8_rx.run(x);
	if (bit >= 0 && k8_rx.carrier)
		this->hdlc_rx_bit(bit);
	k8_g[2].run(x);
	if (self.caller)
		k8_g[3].run(x);
	k8_g[1].run(x);
	if (!k8_g[0].run(x))
		return;
	f32 t = tone_power(300);
	if (self.caller) {
		/* MRe or CRe: its dual tone, then 650 Hz or 400 Hz; ended
		   when none */
		bool on = (k8_g[0].power > t && k8_g[1].power > t) ||
			k8_g[2].power > t || k8_g[3].power > t;
		k8_dual = on ? static_cast<s16>(k8_dual + 1) : 0;
		if (k8_dual >= 3 && !k8_crd)
			k8_crd = 1;
		if (k8_crd == 1 && !on) {
			k8_crd = 2;
			k8_crd_end = self.count;
		}
		return;
	}
	bool dual = k8_g[0].power > t && k8_g[1].power > t;
	k8_dual = dual ? static_cast<s16>(k8_dual + 1) : 0;
	if (k8_dual >= 15)
		k8_crd = 1;
	if (k8_crd == 1 && !dual) {
		k8_crd = 2;
		k8_crd_end = self.count;
	}
}

/* the last message, of type (K8_MSG_*), offers K56flex: its
   non-standard field has K56flex's block (v8bis::k56flex_block(): the I
   and S fields parsed as trees, so a Par(2) block in the S field is
   skipped; issue #246) */
template <class P>
bool V34K56<P>::k8_msg_k56(s16 type) const
{
	return v8bis::k56flex_block(k8_msg, static_cast<size_t>(k8_msg_n),
				    static_cast<u8>(type)) >= 0;
}

/* the responder's MS selects K56flex */
template <class P>
bool V34K56<P>::k8_ms_k56() const
{
	return k8_msg_k56(K8_MSG_MS);
}

/* phase 1 before V.8: CRe (or MRe), the responder's CRd, our CL, its
   MS, our ACK(1); then V.8's ANSam */
template <class P>
s16 V34K56<P>::k8_step(s32 c)
{
	P &self = static_cast<P &>(*this);
	switch (self.state) {
	case K8_MRE:
		/* CRe or MRe (7.1/V.8bis): 1375 + 2002 Hz 400 ms, then 400
		   Hz (CRe) or 650 Hz (MRe) 100 ms */
		if (c == ms2samples(400, self.srate)) {
			k8_o1.set_freq(k8_seg2, self.srate);
			k8_a1 = V34_TONE_AMP * k8_mre_gain;
			k8_a2 = 0;
		}
		if (c >= ms2samples(500, self.srate)) {
			k8_a1 = 0;
			self.set_state(K8_CRD);
			self.txm = TXM_SILENCE;
		}
		break;
	case K8_CRD:
		/* its CRd (1529 + 2225 Hz, then 1900 Hz 100 ms); our CL 120
		   ms after it */
		if (k8_crd == 2 &&
		    self.count - k8_crd_end >= ms2samples(220, self.srate)) {
			DSP_DBG("v34: V.8bis CRd; CL\n");
			k8_frame(&self.v8tx, k8_cl,
				 static_cast<s16>(sizeof(k8_cl)));
			self.v8tx_repeat = 0;
			self.fsk.init(980, 1180, V34_TONE_AMP, 300,
				      self.srate, 1);
			self.txm = TXM_FSK;
			k8_ev = 0;
			self.set_state(K8_CL);
		} else if (c >= ms2samples(1500, self.srate) && !k8_crd) {
			DSP_DBG("v34: V.8bis: no CRd, V.8\n");
			self.txm = TXM_SILENCE;
			self.set_state(V8A_SILENCE);
		}
		break;
	case K8_CL:
		if (self.v8tx.pos >= self.v8tx.n && self.fsk.edge())
			self.txm = TXM_SILENCE;
		if (k8_ev) {
			k8_ev = 0;
			char buf[200];
			s16 i, n = 0;
			for (i = 0; i < k8_msg_n && n < 190; i++)
				n += snprintf(buf + n, sizeof(buf) - n, " %02x",
					      k8_msg[i]);
			DSP_DBG("v34: V.8bis message:%s\n", buf);
			if ((k8_msg[0] & 0x0f) != K8_MSG_MS)
				break;
			k56_on = k8_ms_k56();
			if (k56_on) {
				long b = v8bis::k56flex_block(
					k8_msg, static_cast<size_t>(k8_msg_n),
					K8_MSG_MS);
				k56_ms7 = b >= 0 && k8_msg[b] == 7;
			}
			DSP_DBG("v34: V.8bis MS: %s\n", !k56_on ?
				"no K56flex" : k56_ms7 ?
				"K56flex (a 7-octet block: TRN2A + - - +)" :
				"K56flex");
			self.txm = TXM_SILENCE;
			self.set_state(K8_ACK_GAP);
		} else if (c >= ms2samples(2500, self.srate)) {
			DSP_DBG("v34: V.8bis: no MS, V.8\n");
			self.txm = TXM_SILENCE;
			self.set_state(V8A_SILENCE);
		}
		break;
	case K8_ACK_GAP:
		if (c >= ms2samples(180, self.srate)) {
			static const unsigned char ack[] = { 0x14 };
			k8_frame(&self.v8tx, ack, 1);
			self.v8tx_repeat = 0;
			self.fsk.init(980, 1180, V34_TONE_AMP, 300,
				      self.srate, 1);
			self.txm = TXM_FSK;
			self.set_state(K8_ACK);
		}
		break;
	case K8_ACK:
		if (self.v8tx.pos >= self.v8tx.n && self.fsk.edge()) {
			self.txm = TXM_SILENCE;
			if (k56_on) {
				/* V.8 for V.34 alone: K56flex goes on from
				   phase 2 */
				self.v90 = self.v91 = self.v92 = 0;
			}
			self.set_state(V8A_SILENCE);
		}
		break;

	/* the analogue modem, calling: the digital modem's MRe (heard by
	   the call progress), our CRd 150 ms after it, its CL, our MS,
	   its ACK(1); then V.8 from its ANSam */
	case KC8_MRE:
		if (k8_crd == 2 &&
		    self.count - k8_crd_end >= ms2samples(150, self.srate)) {
			DSP_DBG("v34: V.8bis MRe; CRd\n");
			k8_o1.set_freq(1529, self.srate);
			k8_o2.set_freq(2225, self.srate);
			k8_a1 = k8_a2 = V34_TONE_AMP / 2;
			self.txm = TXM_K8;
			self.set_state(KC8_CRD);
		} else if (c >= ms2samples(2000, self.srate)) {
			DSP_DBG("v34: V.8bis: MRe does not end, V.8\n");
			self.set_state(KC8_ANS);
		}
		break;
	case KC8_CRD:
		/* CRd (8.2/V.8bis): 1529 + 2225 Hz 400 ms, 1900 Hz 100 ms */
		if (c == ms2samples(400, self.srate)) {
			k8_o1.set_freq(1900, self.srate);
			k8_a1 = V34_TONE_AMP;
			k8_a2 = 0;
		}
		if (c >= ms2samples(500, self.srate)) {
			k8_a1 = 0;
			self.txm = TXM_SILENCE;
			k8_ev = 0;
			self.set_state(KC8_CL);
		}
		break;
	case KC8_CL:
		if (k8_ev) {
			k8_ev = 0;
			char buf[200];
			s16 i, n = 0;
			for (i = 0; i < k8_msg_n && n < 190; i++)
				n += snprintf(buf + n, sizeof(buf) - n, " %02x",
					      k8_msg[i]);
			DSP_DBG("v34: V.8bis message:%s\n", buf);
			if ((k8_msg[0] & 0x0f) != K8_MSG_CL)
				break;
			long b = v8bis::k56flex_block(
				k8_msg, static_cast<size_t>(k8_msg_n), K8_MSG_CL);
			if (b < 0) {
				DSP_DBG("v34: V.8bis CL: no K56flex, V.8\n");
				self.set_state(KC8_ANS);
				break;
			}
			unsigned char ms[sizeof(k8_ms)];
			k8_ms_from(k8_msg[b + 7], ms);
			if (env_int("DSP_K56_MS9", 0)) {
				DSP_DBG("v34: V.8bis CL: K56flex; the "
					"Rockwell client's MS (a test)\n");
				k8_frame(&self.v8tx, k8_ms9,
					 static_cast<s16>(sizeof(k8_ms9)));
			} else {
				DSP_DBG("v34: V.8bis CL: K56flex (version "
					"octet %02x); MS %02x\n",
					k8_msg[b + 7], ms[K8_MS_VER]);
				k8_frame(&self.v8tx, ms,
					 static_cast<s16>(sizeof(ms)));
			}
			self.v8tx_repeat = 0;
			self.fsk.init(1650, 1850, V34_TONE_AMP, 300,
				      self.srate, 1);
			self.txm = TXM_FSK;
			self.set_state(KC8_MS);
		} else if (c >= ms2samples(3000, self.srate)) {
			DSP_DBG("v34: V.8bis: no CL, V.8\n");
			self.set_state(KC8_ANS);
		}
		break;
	case KC8_MS:
		if (self.v8tx.pos >= self.v8tx.n && self.fsk.edge()) {
			self.txm = TXM_SILENCE;
			k8_ev = 0;
			self.set_state(KC8_ACK);
		}
		break;
	case KC8_ACK:
		if (k8_ev) {
			k8_ev = 0;
			if ((k8_msg[0] & 0x0f) != K8_MSG_ACK1)
				break;
			k56c_on = 1;
			/* V.8 for V.34 alone: K56flex goes on from phase 2
			   (on a digital line without the digital modem's
			   modes too) */
			self.v90a = self.v92a = 0;
			self.v90 = self.v91 = self.v92 = 0;
			DSP_DBG("v34: V.8bis ACK(1): K56flex\n");
			self.set_state(KC8_ANS);
		} else if (c >= ms2samples(2000, self.srate)) {
			DSP_DBG("v34: V.8bis: no ACK(1), V.8\n");
			self.set_state(KC8_ANS);
		}
		break;
	case KC8_ANS:
		/* its ANSam there 200 ms: V.8 as the call modem */
		k8_ans = self.ans_peak > 300 && self.ans_gone == 0 ?
			k8_ans + 1 : 0;
		if (k8_ans >= ms2samples(200, self.srate)) {
			self.ans_peak = 0;
			self.env_sum = self.env15_re = self.env15_im = 0;
			self.env_cos = self.env_sin = 0;
			self.env_n = 0;
			self.set_state(V8C_LISTEN);
		} else if (c >= ms2samples(5000, self.srate)) {
			DSP_DBG("v34: V.8bis: no ANSam after it\n");
			return DPSTAT_ERROR;
		}
		break;
	default:
		break;
	}
	return 0;
}

/*
 *    phases 3 and 4
 */

/* after our INFO1a: the caller's V.34 transmitter (at the symbol rate
   our INFO1a asked for, on its carrier), our PCM training */
template <class P>
s16 V34K56<P>::k56_start()
{
	P &self = static_cast<P &>(*this);
	if (self.prx.init(self.baud_rx, self.high_rx, 0))
		return -1;
	self.prx_on = 1;
	/* its J: J's 16 bits and an octet */
	self.prx.j24 = 1;
	self.txm = TXM_SILENCE;
	k56t.init(self.alaw);
	/* TRN2A's start: + - - + for SM56's form of MS, the standard one
	   for others (k56_ms7) */
	k56t.as_isdn = !k56_ms7;
	k56t.js = static_cast<u16>(env_int("DSP_K56_JS", 0x89b0));
	/* its phase 4 of 16 points when our Js asks (bit 5) */
	self.prx.trn16 = (k56t.js >> 5) & 1;
	k56_fpos = 0;
	k56_frames = 0;
	k56_down = k56_up = 0;
	k56_mp_in = 0;
	k56_pad = 0;
	k56_rob = 0;
	k56_reneg = 0;
	/* (a test's renegotiation once a call, retrains or not) */
	if (!self.connected)
		k56_rn_test = 0;
	k56_t0 = self.total;
	/* PCM once INFO1a is out of the converters (their delay) */
	self.pcm_tx = 0;
	self.set_state(K3_TRAIN);
	DSP_DBG("v34: K56flex phase 3, the caller at %.0f baud\n",
		v34_symbol_rate(self.baud_rx));
	return 0;
}

/* our MP and MP' (as V.34's, type 0): the upstream rate (N), the
   downstream's (1 to 13 in the answerer to caller field), 11 octets
   each, least significant bit first */
template <class P>
void V34K56<P>::k56_make_mp()
{
	V34Mp mp;
	unsigned char b[88];
	zero(mp);
	mp.rate_ca = k56_up;
	mp.rate_ac = k56_down;
	mp.rate_mask = 0x3FFF;
	mp.asym = 1;
	for (s16 a = 0; a < 2; a++) {
		unsigned char *o = a ? k56t.mpp : k56t.mp;
		mp.ack = a;
		mp.build(b);
		memset(o, 0, 11);
		for (s16 i = 0; i < 88; i++)
			o[i / 8] = static_cast<unsigned char>(
				o[i / 8] | (b[i] & 1) << (i % 8));
	}
}

/* the caller's MP: the rates both ways, the upstream receiver's data
   mode */
template <class P>
s16 V34K56<P>::k56_data_setup()
{
	P &self = static_cast<P &>(*this);
	const V34Mp *r = &self.prx.mp;
	V34Params p;
	s16 n, max = self.max_rate_rx;
	s16 mask = r->rate_mask & 0x3FFF;
	/* (test: DSP_V34_RX_MAX=<n> as for V.34) */
	if (s32 m = env_int("DSP_V34_RX_MAX"); m > 0 && max > m)
		max = static_cast<s16>(m);
	if (r->rate_ca < max)
		max = r->rate_ca;
	for (n = max; n >= 1; n--)
		if ((mask >> (n - 1)) & 1 &&
		    v34_rates[self.prx.baud][n - 1].b)
			break;
	if (n < 1 || p.init(self.prx.baud, n, 0))
		return -1;
	p.states = 16;
	self.prx.start_data(&p, CoreBits{ self.modem });
	k56_up = n;
	self.rate_rx = p.rate;
	/* downstream: what the caller asks for, at most DSP_K56_MAX */
	s32 dmax = env_int("DSP_K56_MAX", 13);
	k56_down = r->rate_ac;
	if (k56_down > dmax)
		k56_down = static_cast<s16>(dmax);
	if (k56_down < 1 || k56_down > 13)
		return -1;
	/* the robbed symbols on the data's own cycle: the data start on
	   TRN1B's grid of 24 (k56_step), so they are the J's */
	if (k56e.init({ 30000 + 2000 * k56_down, k56_pad, self.alaw,
			k56_rob }))
		return -1;
	self.rate_tx = 30000 + 2000 * k56_down;
	k56_make_mp();
	DSP_DBG("v34: K56flex rates: down %" PRId32 ", up %" PRId32
		" (the caller's MP: %d, %d)\n", self.rate_tx, self.rate_rx,
		r->rate_ac, r->rate_ca);
	return 0;
}

/* the next sample down: the training's code, then the data frames
   (B1: 6 frames of ones first) */
template <class P>
s16 V34K56<P>::k56_sample()
{
	P &self = static_cast<P &>(*this);
	unsigned char code;
	if (k56t.seg == K56_DATA && !k56_fpos && k56_reneg == 1) {
		/* our renegotiation: R at a frame's start, then TRN2A,
		   MARK and TRN2B until the caller's MP, as in phase 4 */
		k56t.rn = 1;
		k56t.segment(K56_R2);
		k56_reneg = 2;
		k56_frames = 0;
		self.set_state(K3_TRN2);
		DSP_DBG("v34: K56flex: R (renegotiation)\n");
		code = k56t.next();
	} else if (k56t.seg != K56_DATA) {
		s16 s0 = k56t.seg;
		code = k56t.next();
		if (k56t.seg != s0)
			DSP_DBG("v34: K56flex: segment %d\n", k56t.seg);
	} else {
		/* (the codes counted on: the data start again on TRN1B's
		   grid of 24 after a renegotiation) */
		k56t.total++;
		if (!k56_fpos) {
			unsigned char bits[K56_MAXBITS];
			s16 nb = k56e.frame_bits();
			if (k56_frames < 6)
				memset(bits, 1, sizeof bits);
			else
				CoreBits{ self.modem }.get(bits, nb);
			k56e.frame(bits, k56_codes);
			k56_frames++;
		}
		code = k56_codes[k56_fpos];
		k56_fpos = (k56_fpos + 1) & 7;
	}
	s16 v = v90_ucode_linear(self.alaw, code & 0x7f);
	return code & 0x80 ? v : static_cast<s16>(-v);
}

/* the server's K56flex phases 3 and 4 and data, c samples into the
   state: the next sample sent */
template <class P>
s16 V34K56<P>::k56_step(s32 c)
{
	P &self = static_cast<P &>(*this);
	switch (self.state) {
	case K3_TRAIN:
		if (!self.pcm_tx && c >= ms2samples(40, self.srate))
			self.pcm_tx = 1;
		/* the silence after Js until the caller's J (its S, S-bar,
		   PP and TRN came after our Js) */
		if (k56t.seg == K56_SIL2 && k56t.len >= 0) {
			k56t.len = -1;
			k56_t0 = self.total;
		}
		if (k56t.seg == K56_SIL2 && (self.prx.ev_j ||
		    self.total - k56_t0 >= ms2samples(3000, self.srate))) {
			if (self.prx.ev_j)
				DSP_DBG("v34: K56flex: the caller's J (%s, "
					"robbed bits %#04x); R\n",
					self.prx.j16 ? "16 point" : "4 point",
					self.prx.j_rbs);
			else
				DSP_DBG("v34: K56flex: no J from the caller; "
					"R\n");
			/* its J's octet: the pad in bits 6 and 7, the
			   robbed symbols in bits 0 to 5 (SM56's
			   SC_A56_Gen_JA_RBS); TRN2B's and MP's magnitudes
			   are then the pad's (DSP_K56_RBS=<octet>: the
			   octet the J would have, for a test) */
			if (self.prx.ev_j || env_int("DSP_K56_RBS", -1) >= 0) {
				s32 o = env_int("DSP_K56_RBS", self.prx.j_rbs);
				k56_pad = static_cast<s16>((o >> 6) & 3);
				if (k56_pad > 2)
					k56_pad = 0;
				k56_rob = static_cast<unsigned char>(o & 63);
				k56t.pad = k56_pad;
			}
			/* R on the symbols' grid: the silence 12288 at
			   least, in eights (the caller's receiver keeps
			   its timing and phase through it) */
			k56t.len = (k56t.n + 7) & ~7;
			if (k56t.len < k56_seg_len[K56_SIL2])
				k56t.len = k56_seg_len[K56_SIL2];
			self.set_state(K3_TRN2);
		}
		break;
	case K3_TRN2:
		/* a renegotiation's TRN2A: K56_RN_TRN2A (SM56 takes MARK
		   only 924 to about 5000 symbols into it:
		   SC_Phase4_Look_For_Zero, SC_A56_RnegoState_testRtrn) */
		if (k56_reneg && k56t.seg == K56_TRN2A &&
		    k56t.len == k56_seg_len[K56_TRN2A])
			k56t.len = K56_RN_TRN2A;
		/* TRN2B until the caller's MP */
		if (k56t.seg == K56_TRN2B && k56t.len >= 0) {
			k56t.len = -1;
			k56_t0 = self.total;
		}
		/* (a renegotiation of ours: the caller's S, its answer) */
		self.prx.ev_reneg = 0;
		if (self.prx.ev_mp && !k56_mp_in) {
			k56_mp_in = 1;
			if (k56_data_setup()) {
				DSP_DBG("v34: K56flex: no common rate\n");
				return k56_fail("no common data rate");
			}
		}
		/* (MP, MP' and E are 1420 codes, 1432 in a renegotiation:
		   the data start on TRN1B's grid of 24, where the caller's
		   J counts its robbed symbols from) */
		if (k56t.seg == K56_TRN2B && k56_mp_in &&
		    k56t.n >= 2048 &&
		    (k56t.total + (k56t.rn ? 1432 : 1420) - k56t.t1b) % 24 ==
		    0) {
			k56t.segment(K56_MP);
			self.set_state(K4_MP);
		} else if (k56t.seg == K56_TRN2B &&
			   self.total - k56_t0 >= ms2samples(8000, self.srate)) {
			DSP_DBG("v34: K56flex: no MP from the caller\n");
			return k56_fail("no MP");
		}
		break;
	case K4_MP:
		/* MP, MP', E and B1 down; the caller's MP', E */
		self.prx.ev_reneg = 0;
		if (k56t.seg == K56_DATA && self.prx.ev_e && k56_reneg) {
			k56_reneg = 0;
			self.set_state(K4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			DSP_DBG("v34: K56flex renegotiated " RATE_FMT "\n",
				self.rate_tx, self.rate_rx);
		} else if (k56t.seg == K56_DATA && self.prx.ev_e &&
			   self.retraining && self.connected) {
			self.retraining = 0;
			self.set_state(K4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			DSP_DBG("v34: K56flex retrained " RATE_FMT "\n",
				self.rate_tx, self.rate_rx);
		} else if (k56t.seg == K56_DATA && self.prx.ev_e) {
			self.retraining = 0;
			self.set_state(K4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			self.connected = 1;
			DSP_DBG("v34: K56flex connect " RATE_FMT "\n",
				self.rate_tx, self.rate_rx);
			self.stat_dp(DP_K56);
			k56_rn_at = self.test_samples("DSP_K56_RENEG");
			return DPSTAT_CONNECT;
		}
		break;
	case K4_DATA:
		/* the caller's tone B: its retrain; its S: its
		   renegotiation; or ours (tests) */
		if (self.rt_blocks >= 6 && !k56_reneg) {
			self.retrain("tone B", RT_REMOTE);
		} else if (self.prx.ev_reneg) {
			self.prx.ev_reneg = 0;
			if (!k56_reneg)
				k56_reneg_start("the caller's", true);
		} else if (k56_rn_at && c >= k56_rn_at && !k56_rn_test &&
			   !k56_reneg) {
			k56_rn_test = 1;
			k56_reneg_start("test", false);
		} else if (self.retrain_at && c >= self.retrain_at &&
			   !self.retrains && !k56_reneg) {
			/* test: DSP_V34_RETRAIN */
			self.retrain("test");
		}
		break;
	default:
		break;
	}
	return 0;
}

/* a rate renegotiation, the digital modem's: R at the next frame's
   start (k56_sample), then as phase 4 from R; the caller's S, S-bar,
   TRN, MP, MP' and E up (SM56's SC_A56Data_Handler: R in its data,
   or its own S) */
template <class P>
void V34K56<P>::k56_reneg_start(const char *why, bool remote)
{
	P &self = static_cast<P &>(*this);
	DSP_DBG("v34: K56flex renegotiation (%s), upstream mse %.3f\n", why,
		self.prx.mse);
	self.stat_reneg(remote);
	k56_reneg = 1;
	k56_mp_in = 0;
	self.prx.ev_mp = self.prx.ev_e = 0;
}

/* phases 3 and 4 failed: the fallback; in a renegotiation, the end
   of the call */
template <class P>
s16 V34K56<P>::k56_fail(const char *why)
{
	P &self = static_cast<P &>(*this);
	/* (in a retrain: once more, as V.90's) */
	if (self.retraining && self.connected) {
		if (self.retrains >= 4) {
			DSP_DBG("v34: K56flex: %s, %d retrains, giving up\n",
				why, self.retrains);
			return DPSTAT_ERROR;
		}
		self.retrain(why);
		return 0;
	}
	if (!k56_reneg)
		return self.fallback(why);
	DSP_DBG("v34: K56flex renegotiation failed (%s)\n", why);
	return DPSTAT_ERROR;
}

/* the law field of INFO1's frequency offset, K56flex's mark (1 in
   bits 0 and 1): INFO1c's in bit 3, INFO1a's in bit 2 (1 A-law) */
enum { K56_FO_MARK = 1, K56_FO_LAW_A = 2, K56_FO_LAW_C = 3 };

/* the analogue modem's INFO1c frequency offset field: 0 without
   K56flex; else 1, and bit 3 set if its known law is A-law (an
   unknown law says mu-law, as a client set for the USA does) */
template <class P>
s32 V34K56<P>::k56_info1c() const
{
	const P &self = static_cast<const P &>(*this);
	if (!k56c_on)
		return 0;
	return K56_FO_MARK | (k56c_law && self.alaw ? 1 << K56_FO_LAW_C : 0);
}

/* the digital modem: true if the caller's INFO1c frequency offset fo
   asks for K56flex in our law.  A client in the other law continues
   with V.34 when our INFO1a gives our law (issue #343: a mu-law
   Conexant HCF client behind an A-law line).  Thus we leave K56flex
   out of INFO1a, and the two modems continue with V.34 together */
template <class P>
bool V34K56<P>::k56_info1c_ok(s16 fo) const
{
	const P &self = static_cast<const P &>(*this);
	if ((fo & ~(1 << K56_FO_LAW_C)) != K56_FO_MARK)
		return false;
	s16 law = (fo >> K56_FO_LAW_C) & 1;
	if (law != (self.alaw ? 1 : 0)) {
		DSP_DBG("v34: K56flex: the caller's law is %s, the line's is "
			"%s; V.34\n", law ? "A-law" : "mu-law",
			self.alaw ? "A-law" : "mu-law");
		return false;
	}
	return true;
}

/* the analogue modem: true if the digital modem's INFO1a frequency
   offset fo says K56flex in a law that we take (ours if we know it,
   else its own, which we then use) */
template <class P>
bool V34K56<P>::k56_info1a_ok(s16 fo)
{
	P &self = static_cast<P &>(*this);
	if ((fo & 3) != K56_FO_MARK)
		return false;
	s16 law = (fo >> K56_FO_LAW_A) & 1;
	if (k56c_law && law != (self.alaw ? 1 : 0)) {
		DSP_DBG("v34: K56flex: the digital modem's law is %s, ours is "
			"%s\n", law ? "A-law" : "mu-law",
			self.alaw ? "A-law" : "mu-law");
		return false;
	}
	self.alaw = law;
	return true;
}

/*
 *    the analogue modem's phases 3 and 4
 */

/* after the digital modem's INFO1a marked K56flex: our V.34
   transmitter at the symbol rate it asked for (the caller's, GPC), the
   PCM receiver on the line; silent until its Js */
template <class P>
s16 V34K56<P>::k56c_start()
{
	P &self = static_cast<P &>(*this);
	self.ptx.init(self.baud_tx, self.high_tx, 1);
	/* our J: 0x89b0 (16 point), then a robbed-bit octet: none */
	self.ptx.j24 = 1;
	self.ptx.jword = 0x89b0;
	self.ptx.j_rbs = 0;
	self.txm = TXM_PRIMARY;
	k56rx.init(self.alaw, self.line_rate);
	k56_rx = 1;
	k56_quiet = 0;
	k56_reneg = 0;
	/* (a test's renegotiation once a call, retrains or not) */
	if (!self.connected)
		k56_rn_test = 0;
	k56_rn_downs = 0;
	k56_rn_from = 0;
	k56_rn_cap = 13;
	k56_t0 = self.total;
	/* (the PCM codes' DC is theirs, as V.90's) */
	if (self.rt)
		self.rt->pcm = 1;
	self.set_state(KC3_WAIT);
	DSP_DBG("v34: K56flex phase 3, the analogue modem at %.0f baud, "
		"%s\n", v34_symbol_rate(self.baud_tx),
		self.alaw ? "A-law" : "u-law");
	return 0;
}

/* the digital modem's MP: the rates both ways, our data encoder */
template <class P>
s16 V34K56<P>::k56c_data_setup()
{
	P &self = static_cast<P &>(*this);
	const V34Mp &m = k56rx.mp;
	V34Params p;
	s16 n = m.rate_ca;
	if (k56rx.bad || n < 1 || n > 14 ||
	    !v34_rates[self.ptx.baud][n - 1].b || p.init(self.ptx.baud, n, 0))
		return -1;
	p.states = 16;
	self.ptx.start_data(&p, CoreBits{ self.modem });
	self.rate_tx = p.rate;
	self.rate_rx = 30000 + 2000 * m.rate_ac;
	DSP_DBG("v34: K56flex rates: up %" PRId32 ", down %" PRId32 "\n",
		self.rate_tx, self.rate_rx);
	return 0;
}

/* our MP: the most we send, the most we take down: what the pad, the
   robbed bits and the error allow (k56rx.max_rate), at most
   DSP_K56_MAX (13: 56000 bit/s) and k56_rn_cap */
template <class P>
void V34K56<P>::k56c_mp()
{
	P &self = static_cast<P &>(*this);
	V34Tx &t = self.ptx;
	V34Mp *mp = &t.mp;
	zero(*mp);
	mp->rate_ca = self.rate_cap(MDMPRM_MAX_RATE);
	s16 rd = k56rx.max_rate();
	s32 dmax = env_int("DSP_K56_MAX", 13);
	if (rd > dmax)
		rd = static_cast<s16>(dmax);
	if (rd > k56_rn_cap)
		rd = k56_rn_cap;
	if (rd < 1)
		rd = 1;
	mp->rate_ac = rd;
	DSP_DBG("v34: K56flex: down at most %" PRId32 " bit/s "
		"(equaliser mse %.5f)\n", 30000 + 2000 * rd, k56rx.mse);
	mp->rate_mask = 0x3FFF;
	mp->asym = 1;
	self.tx_next(KC4_MP, V34_TX_MP);
	k56_t0 = self.total;
}

/* a rate renegotiation as the analogue modem, ours or our answer to
   the digital modem's R: S 128 T, S-bar 16 T, TRN (4 points), then
   MP (at most cap down) and MP', E, as phase 4; the digital modem's
   R, TRN2A ... E down (SM56's SC_A56_Rate_Renego_Init) */
template <class P>
void V34K56<P>::k56c_reneg(const char *why, s16 cap, bool remote)
{
	P &self = static_cast<P &>(*this);
	V34Tx &t = self.ptx;
	DSP_DBG("v34: K56flex renegotiation (%s): down at most %" PRId32
		", error %.2f\n", why, 30000 + 2000 * static_cast<s32>(cap),
		k56rx.data_err());
	self.stat_reneg(remote);
	k56_reneg = 1;
	k56_rn_cap = cap;
	t.data_on = 0;
	t.ack_mp = 0;
	t.mp_sent = 0;
	t.trn16 = 0;
	k56_t0 = self.total;
	self.tx_next(KC5_S, V34_TX_S);
}

/* the data's error, as SM56's SC_A56_Data_setRtrnOrRnego (rate r):
   checked every 500 ms against the limits of SC_A56_getRateNegoThd,
   from the error each rate allows (k56rx.lim, L(r)):
     down: (L(r) + L(r - 1)) / 2, none at 32000 bit/s;
     retrain: 4 times that;
     up: 0.8 L(r + 1) + 0.2 L(r + 2), none at the top or from the
	 rate a renegotiation went down to.
   3 checks in a row above the retrain limit, or a 6th renegotiation
   down: a retrain; 4 above the down
   limit: down one rate; 17 below the up limit: up */
template <class P>
s16 V34K56<P>::k56c_watch()
{
	P &self = static_cast<P &>(*this);
	k56_em += k56rx.data_err();
	if (++k56_em_n < ms2samples(500, self.srate))
		return 0;
	f64 e = k56_em / k56_em_n;
	k56_em = 0;
	k56_em_n = 0;
	s16 r = static_cast<s16>((self.rate_rx - 30000) / 2000);
	if (r < 1 || r > K56_NRATES)
		return 0;
	const f64 *L = k56rx.lim;
	s32 dmax = env_int("DSP_K56_MAX", 13);
	f64 down = r > 1 ? (L[r - 1] + (L[r - 2] > 0 ? L[r - 2] :
					    2 * L[r - 1])) / 2 : 1e30;
	f64 up = 0;
	if (r < K56_NRATES && r < dmax && r != k56_rn_from)
		up = 0.8 * L[r] + 0.2 * L[r + 1 < K56_NRATES ? r + 1 : r];
	k56_rn_bad = e > 4 * down ? static_cast<s16>(k56_rn_bad + 1) : 0;
	if (e > down)
		k56_rn_cnt = static_cast<s16>(k56_rn_cnt > 0 ? k56_rn_cnt + 1 : 1);
	else if (e < up)
		k56_rn_cnt = static_cast<s16>(k56_rn_cnt < 0 ? k56_rn_cnt - 1 : -1);
	else
		k56_rn_cnt = 0;
	if (k56_rn_bad > 2) {
		/* (SM56's cause 0x10) */
		k56_rn_bad = k56_rn_cnt = 0;
		k56_rn_from = 0;
		self.retrain("errors");
	} else if (k56_rn_cnt > 3 && ++k56_rn_downs > 5) {
		/* (SM56's cause 0x23) */
		k56_rn_cnt = 0;
		k56_rn_downs = 0;
		k56_rn_from = 0;
		self.retrain("too many renegotiations");
	} else if (k56_rn_cnt > 3) {
		k56_rn_cnt = 0;
		k56_rn_from = static_cast<s16>(r - 1);
		k56c_reneg("rate down", static_cast<s16>(r - 1), false);
	} else if (k56_rn_cnt < -16) {
		k56_rn_cnt = 0;
		k56c_reneg("rate up", 13, false);
	}
	return 0;
}

/* the analogue modem's phases 3 and 4 and data, c samples into the
   state */
template <class P>
s16 V34K56<P>::k56c_step(s32 c)
{
	P &self = static_cast<P &>(*this);
	V34Tx &t = self.ptx;
	switch (self.state) {
	case KC3_WAIT:
		/* the digital modem's training until its Js, then our S */
		if (k56rx.ev_js) {
			/* our J's octet: TRN1B's pad and robbed bits */
			t.j_rbs = k56rx.j_rbs;
			DSP_DBG("v34: K56flex: Js %#06x; S (our J's robbed "
				"bits %#04x)\n", k56rx.js, k56rx.j_rbs);
			self.tx_next(KC3_S, V34_TX_S);
		} else if (self.total - k56_t0 >= ms2samples(10000,
							      self.srate)) {
			DSP_DBG("v34: K56flex: no training from the digital "
				"modem\n");
			return self.fallback("no K56flex training");
		}
		break;
	case KC3_S:
		if (t.n >= 128)
			self.tx_next(KC3_SBAR, V34_TX_SBAR);
		break;
	case KC3_SBAR:
		if (t.n >= 16)
			self.tx_next(KC3_PP, V34_TX_PP);
		break;
	case KC3_PP:
		if (t.n >= 288)
			self.tx_next(KC3_TRN, V34_TX_TRN);
		break;
	case KC3_TRN:
		if (t.n >= 2048) {
			self.tx_next(KC3_J, V34_TX_J);
			k56_t0 = self.total;
		}
		break;
	case KC3_J:
		/* J until its TRN2A, then J' after a whole J; our phase 4
		   of 16 points if its Js asked */
		if (k56rx.ev_trn2a && t.n % 12 == 0) {
			t.trn16 = (k56rx.js >> 5) & 1;
			DSP_DBG("v34: K56flex: TRN2A; J'\n");
			self.tx_next(KC4_TRN, V34_TX_JP);
		} else if (self.total - k56_t0 >= ms2samples(8000,
							      self.srate)) {
			DSP_DBG("v34: K56flex: no R after our J\n");
			return self.fallback("no K56flex phase 4");
		}
		break;
	case KC4_TRN:
		if (t.seg == V34_TX_TRN && t.n >= 2048)
			k56c_mp();
		break;
	case KC4_MP:
		if (k56rx.ev_mp && !t.ack_mp) {
			if (k56c_data_setup()) {
				DSP_DBG("v34: K56flex: no common rate\n");
				return k56_fail("no common data rate");
			}
			t.ack_mp = 1;
		}
		/* E after a whole MP' once its MP' has come */
		if (k56rx.ev_mpack && t.mp_sent >= 1 && t.mp.ack &&
		    t.pos >= t.nbits)
			self.tx_next(KC4_E, V34_TX_E);
		else if (self.total - k56_t0 >= ms2samples(8000, self.srate)) {
			DSP_DBG("v34: K56flex: no MP from the digital "
				"modem\n");
			return k56_fail("no MP");
		}
		break;
	case KC4_E:
		if (t.seg == V34_TX_DATA && k56rx.ev_data && k56_reneg) {
			k56_reneg = 0;
			self.set_state(KC4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			k56_em = 0;
			k56_em_n = 0;
			k56_rn_bad = k56_rn_cnt = 0;
			DSP_DBG("v34: K56flex renegotiated " RATE_FMT
				" (analogue modem)\n", self.rate_tx,
				self.rate_rx);
		} else if (t.seg == V34_TX_DATA && k56rx.ev_data &&
			   self.retraining && self.connected) {
			self.retraining = 0;
			self.set_state(KC4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			k56_em = 0;
			k56_em_n = 0;
			k56_rn_bad = k56_rn_cnt = 0;
			DSP_DBG("v34: K56flex retrained " RATE_FMT
				" (analogue modem)\n", self.rate_tx,
				self.rate_rx);
		} else if (t.seg == V34_TX_DATA && k56rx.ev_data) {
			self.retraining = 0;
			self.set_state(KC4_DATA);
			self.set_rates(self.rate_tx, self.rate_rx);
			self.connected = 1;
			DSP_DBG("v34: K56flex connect " RATE_FMT
				" (analogue modem)\n", self.rate_tx,
				self.rate_rx);
			self.stat_dp(DP_K56);
			k56_em = 0;
			k56_em_n = 0;
			k56_rn_bad = k56_rn_cnt = 0;
			k56_rn_at = self.test_samples("DSP_K56_RENEG");
			if (const char *e = pump_test_env("DSP_K56_RENEG",
							  self.caller))
				k56_rn_to = static_cast<s16>(
					strchr(e, ':') ? atoi(strchr(e, ':') + 1) :
					13);
			return DPSTAT_CONNECT;
		}
		break;
	case KC4_DATA:
		/* the PCM signal gone: carrier lost */
		k56_quiet = k56rx.dpow < 1e-3f * k56rx.level * k56rx.level ?
			k56_quiet + 1 : 0;
		self.stat_carrier(!k56_quiet);
		if (k56_quiet >= self.carrier_loss) {
			DSP_DBG("v34: K56flex: carrier lost\n");
			return DPSTAT_ERROR;
		}
		if (c % ms2samples(1000, self.srate) == 0)
			DSP_DBG("v34: K56flex data: error %.2f rms (%.1f dB), "
				"%" PRId32 " code errors, timing %+.2f ppm\n",
				sqrtf(k56rx.de_mse),
				10 * log10f(k56rx.dpow /
					    (k56rx.de_mse + 1e-6f)),
				k56rx.dec.errors, k56rx.ppm());
		/* the digital modem's retrain (its tone A) */
		if (self.rt_blocks >= 6) {
			self.retrain("tone A", RT_REMOTE);
			break;
		}
		/* the digital modem's renegotiation (its R) */
		if (k56rx.ev_reneg_r) {
			k56rx.ev_reneg_r = 0;
			k56c_reneg("the digital modem's", 13, true);
			break;
		}
		if (k56_rn_at && c >= k56_rn_at && !k56_rn_test) {
			k56_rn_test = 1;
			k56c_reneg("test", k56_rn_to, false);
			break;
		}
		if (self.retrain_at && c >= self.retrain_at &&
		    !self.retrains) {
			/* test: DSP_V34_RETRAIN */
			self.retrain("test");
			break;
		}
		return k56c_watch();
	case KC5_S:
		if (t.n >= 128)
			self.tx_next(KC5_SBAR, V34_TX_SBAR);
		break;
	case KC5_SBAR:
		if (t.n >= 16)
			self.tx_next(KC5_TRN, V34_TX_TRN);
		break;
	case KC5_TRN:
		/* TRN until the digital modem's R and 4096 symbols of its
		   TRN2A (the error measured again for our MP) */
		k56rx.ev_reneg_r = 0;
		if (t.n >= 2048 && k56rx.k_trn2a >= 0 &&
		    k56rx.k >= k56rx.k_trn2a + 4096)
			k56c_mp();
		else if (self.total - k56_t0 >= ms2samples(6000, self.srate))
			return k56_fail("no R after our S");
		break;
	default:
		break;
	}
	return 0;
}

#endif
