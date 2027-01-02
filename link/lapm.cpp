/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    lapm.cpp - V.42 LAPM, the error correcting procedure (clause 8):
 *               XID negotiation, establishment, the data phase with REJ
 *               and timer recovery, release
 *
 *    Clause numbers are those of V.42 (03/2002).  Control frames (S, U,
 *    XID) wait in a ring of their own and go out first, oldest first.
 *    I frames are filled with the DTE's characters only when one may go
 *    out, and stay in the other ring until the remote acknowledges them.
 *    T401 is the Link's bit timer, which counts transmitted bits.
 *
 *    The 32-bit FCS (8.10.2, 10 c): the originator asks for it in its
 *    XID (Config::fcs32); an answerer that agrees checks the frames
 *    after its XID response against both FCSs and goes on in the FCS
 *    of the SABME, while the originator sends everything from its
 *    SABME on with an FCS-32 and checks for both until the first one
 *    comes back.
 *
 */

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "dm_types.h"
#include "hayes_xid.h"
#include "link.h"

namespace dlink {

/* the address octet (8.2.1, Table 6; DLCI 0, one octet): the
   originator's commands and the answerer's responses carry ADDR_ORIG,
   the answerer's commands and the originator's responses ADDR_ANS */
static const u8 ADDR_ORIG = 0x03, ADDR_ANS = 0x01;

/* the first control octet (8.2.2, Tables 7 and 8, modulo 128): S frames
   as a whole (N(R) and P/F are in the second octet), U frames with
   their P/F bit (PF) masked off */
static const u8 S_RR = 0x01, S_RNR = 0x05, S_REJ = 0x09, S_SREJ = 0x0d;
/* the first octet of a UI frame's information field, bit 8 apart
   (Table 12/V.42) */
static const u8 UI_BRK = 0x40, UI_BRKACK = 0x60;
static const u8 U_SABME = 0x6f, U_DM = 0x0f, U_UI = 0x03, U_DISC = 0x43,
	U_UA = 0x63, U_FRMR = 0x87, U_XID = 0xaf, U_TEST = 0xe3;
static const u8 PF = 0x10;

/* the XID information field (12.2): the general purpose format, the
   parameter negotiation and private parameter groups and the user data
   subfield (which has no GL), and their parameters (Tables 11a, b, c) */
static const u8 FI_GENERAL = 0x82;
static const u8 GI_PARAM = 0x80, GI_PRIVATE = 0xf0, GI_USER = 0xff;
static const u8 PI_HDLC_OPT = 3, PI_N401_TX = 5, PI_N401_RX = 6,
	PI_K_TX = 7, PI_K_RX = 8;
static const u8 PI_V42BIS_SET = 0, PI_V42BIS_P0 = 1, PI_V42BIS_N2 = 2,
	PI_V42BIS_N7 = 3;
static const u8 PI_V44_SET = 0x40, PI_V44_C0 = 0x41, PI_V44_P0 = 0x42,
	PI_V44_P1T = 0x43, PI_V44_P1R = 0x44, PI_V44_P2T = 0x45,
	PI_V44_P2R = 0x46, PI_V44_P3T = 0x47, PI_V44_P3R = 0x48;
/* zstd's private set (Annex F/V.cvm), in the private parameter group
   after V.42bis's (in V.44's user data subfield Intel's 537EP drops the
   call): "ZST", its P0 (as V.42bis's), the window's log, the
   dictionary's ID (0: none) */
static const u8 PI_ZSTD_SET = 0x60, PI_ZSTD_P0 = 0x61, PI_ZSTD_WIN = 0x62,
	PI_ZSTD_DICT = 0x63;
/* USRobotics HST, in the user data subfield after V.44's (a Courier's
   XID; docs/dsp/hst.md): "HST" (PI 0xff), its capability (PI 0xc0: the
   options, bit 0 HST, bit 1 its online fallback, bit 2 the 450 bit/s
   back channel, then the forward rates, Config::hst; low octet first),
   and a PI 0xf1 of 6 that the Courier always sends, meaning unknown */
static const u8 PI_HST_SET = 0xff, PI_HST_CAP = 0xc0, PI_HST_F1 = 0xf1;
static const u8 HST_OPTS = 0x01, HST_F1 = 6;
/* MNP 10's upgrade (-K1; a Microcom modem's XID): one parameter PI
   0xff in the user data subfield holding "MNPI" (PI 1) then MNP's LR
   parameters (Mnp::upgrade_params()) */
static const u8 PI_MNPI = 0xff, PI_MNPI_ID = 0x01;

/* the HDLC optional functions we send (PL 3; Note 1 of Table 11a: bit
   position 1 is the low-order bit of the first octet): the ISO bit
   positions 2, 4, 8, 9, 12 and 16, so neither SREJ nor TEST is asked
   for; position 17 asks for or agrees to the 32-bit FCS, and a response
   that agrees clears 16 (the 16-bit FCS) */
static const u32 HDLC_OPT = 0x8a8900, HDLC_OPT_FCS16 = 0x008000,
	HDLC_OPT_FCS32 = 0x000001;

/* T401's bits when the data pump's rate is not known */
static const s32 T401_NO_RATE = 57600;

enum {
	SEQ_MASK = 0x7f,                /* sequence numbers modulo 128 */
	XID_DELAY = 384,                /* the originator's flags before its
					   first XID (48 octets) */
	NO_LIMIT = INT32_C(1) << 30,    /* the largest received value that
					   we keep */
	V42BIS_DFLT_N2 = 512,           /* V.42bis's defaults (5.1) */
	V42BIS_DFLT_N7 = 6,
	V44_DFLT_P1 = 1024,             /* V.44's defaults (Table 10/V.44);
					   P3's is 3 x P1 */
	V44_DFLT_P2 = 255,
	XID_MNPI_MAX = 64,      /* MNP's parameters in our XID (-K1) */
	XID_MAX = 90 + HAYES_SETS_LEN + 18 + 8 + XID_MNPI_MAX + 12,
				/* our longest XID frame: V.42bis and V.44
				   both offered, the Hayes sets, zstd's, MNP's
				   parameters with their header, HST's set */
};

static_assert(XID_MAX <= s32{LAPM_XID_ROOM}, "an XID fits a frame slot");
static_assert(4 + LAPM_MAX_INFO <= LAPM_XID_ROOM,
	      "a U frame with user data fits a frame slot");


/*
 *    helpers
 *
 */

/* b - a, modulo 128 */
static s16 seq_diff(u8 b, u8 a)
{
	return (b - a) & SEQ_MASK;
}


/* P0 (V.42bis Annex A) counts its directions from the negotiation's
   initiator, Config::comp from us (bit 0: we decode): the two bits
   exchanged */
static s16 swap_dirs(s16 dirs)
{
	return (dirs & 1) << 1 | (dirs >> 1 & 1);
}

/* the value for k or N401 when ours and the remote's differ (9.2.3,
   9.2.4: between the initiator's and the default dflt): the default
   when they lie on its two sides, else the one nearer to it */
static u32 settle(u32 ours, u32 remote, u32 dflt)
{
	if ((ours < dflt) != (remote < dflt))
		return dflt;
	return ours < dflt ? std::max(ours, remote) : std::min(ours, remote);
}

/* a parameter: PI, PL, and v in PL octets, the most significant first;
   where the next one goes */
static u8 *put_param(u8 *p, u8 pi, u32 v, s16 pl)
{
	*p++ = pi;
	*p++ = static_cast<u8>(pl);
	while (pl--)
		*p++ = static_cast<u8>(v >> 8 * pl);
	return p;
}

/* a parameter set identification: PI, PL 3 and the three characters of
   id; where the next parameter goes */
static u8 *put_id(u8 *p, u8 pi, const char *id)
{
	*p++ = pi;
	*p++ = 3;
	memcpy(p, id, 3);
	return p + 3;
}

/* the GI and GL of the group whose three header octets are at g and
   whose parameters end at end */
static void put_group(u8 *g, u8 gi, const u8 *end)
{
	const s16 gl = static_cast<s16>(end - g - 3);
	g[0] = gi;
	g[1] = static_cast<u8>(gl >> 8);
	g[2] = static_cast<u8>(gl);
}

/* a parameter value of n octets, the most significant first */
static u32 get_be(const u8 *p, s16 n)
{
	u32 v = 0;
	while (n--)
		v = v << 8 | *p++;
	return v;
}

/* a parameter value of n octets, the least significant first */
static u32 get_le(const u8 *p, s16 n)
{
	u32 v = 0;
	while (n--)
		v = v << 8 | p[n];
	return v;
}

/* a received value as a Config field: at most NO_LIMIT */
static s32 bounded(u32 v)
{
	return static_cast<s32>(std::min<u32>(v, NO_LIMIT));
}

/* the parameters (PI, PL, PV) in the n octets at p, each given to
   fn(pi, pv, pl); one that runs past the end ends them */
template <class Fn>
static void for_each_param(const u8 *p, s16 n, Fn fn)
{
	for (s16 i = 0; i + 2 <= n;) {
		const s16 pl = p[i + 1];
		if (i + 2 + pl > n)
			break;
		fn(p[i], p + i + 2, pl);
		i += 2 + pl;
	}
}

/* the groups of the XID information field x of len octets (12.2.2),
   after its format identifier: the parameters of the parameter
   negotiation group to param, of the private group to priv, of the user
   data subfield (the last, with no GL) to user, each as for
   for_each_param(); a group that runs past the end ends them */
template <class Param, class Priv, class User>
static void for_each_group(const u8 *x, s16 len, Param param, Priv priv,
			   User user)
{
	for (s16 i = 1; i < len;) {
		const u8 gi = x[i];
		if (gi == GI_USER) {
			for_each_param(x + i + 1, len - i - 1, user);
			break;
		}
		if (i + 3 > len)
			break;
		const s32 gl =
			static_cast<s32>(x[i + 1]) << 8 | x[i + 2];
		if (i + 3 + gl > len)
			break;
		if (gi == GI_PARAM)
			for_each_param(x + i + 3, gl, param);
		else if (gi == GI_PRIVATE)
			for_each_param(x + i + 3, gl, priv);
		i += 3 + gl;
	}
}


/*
 *    the call
 *
 */

/* a new call over link: disconnected, no negotiation, REJ or busy
   condition, never up; the addresses of our role; our windows and
   information fields (bounded by what the frame slots hold); both
   rings empty, sequence numbers 0 */
void Lapm::init(Link *link, s16 tx_win, s16 rx_win, s16 tx_info,
		s16 rx_info)
{
	link_ = link;
	state_ = IDLE;
	config_ = was_up_ = reject_ = busy_ = peer_busy_ = false;
	hst_pending_ = false;
	mnp_agreed_ = mnp_pending_ = false;
	v76_ = false;
	fcs32_asked_ = fcs32_ = false;
	no_zstd_ = false;
	xid_old_ = xid_rsp_ = 0;
	xid_held_.clear();
	xid_done_ = false;
	hayes_rx_ = false;
	cmd_ud_.clear();
	rsp_ud_.clear();
	rtx_count_ = 0;
	vrb_ = 0;
	backlog_.clear();
	cmd_addr_ = link->caller() ? ADDR_ORIG : ADDR_ANS;
	rsp_addr_ = link->caller() ? ADDR_ANS : ADDR_ORIG;
	tx_win_ = static_cast<u16>(
		std::clamp<s16>(tx_win, 0, LAPM_MAX_WIN));
	rx_win_ = static_cast<u16>(
		std::clamp<s16>(rx_win, 0, LAPM_MAX_WIN));
	tx_info_ = static_cast<u16>(
		std::clamp<s16>(tx_info, 0, LAPM_MAX_INFO));
	rx_info_ = static_cast<u16>(
		std::clamp<s16>(rx_info, 0, LAPM_MAX_INFO));
	for (s16 i = 0; i < INFO_FRAMES; i++) {
		Frame &f = info_buf_[i].frame;
		f = Frame();
		f.buf = info_buf_[i].buf;
		f.next = &info_buf_[(i + 1) % INFO_FRAMES].frame;
	}
	for (s16 i = 0; i < CTRL_FRAMES; i++) {
		Frame &f = ctrl_buf_[i].frame;
		f = Frame();
		f.buf = ctrl_buf_[i].buf;
		f.next = &ctrl_buf_[(i + 1) % CTRL_FRAMES].frame;
	}
	sent_info_ = tx_info_frame_ = info_list_ = &info_buf_[0].frame;
	tx_ctrl_ = ctrl_list_ = &ctrl_buf_[0].frame;
	vs_ = va_ = vr_ = vs_hi_ = 0;
}

/* V.76: a DLC (dlci) of the multiplexer, which is the HDLC framer and
   hands us its frames: the address octet (6.1/V.76: the DLCI, C/R, EA
   1) of our commands has C/R 1 at the initiator, 0 at the responder;
   the windows and information fields as for init() */
void Lapm::set_dlc(u8 dlci, bool initiator, s16 tx_win, s16 rx_win,
		   s16 tx_info, s16 rx_info)
{
	v76_ = true;
	const u8 a = static_cast<u8>((dlci & 0x3f) << 2 | 1);
	cmd_addr_ = static_cast<u8>(a | (initiator ? 2 : 0));
	rsp_addr_ = static_cast<u8>(a | (initiator ? 0 : 2));
	tx_win_ = static_cast<u16>(std::clamp<s16>(tx_win, 1, LAPM_MAX_WIN));
	rx_win_ = static_cast<u16>(std::clamp<s16>(rx_win, 1, LAPM_MAX_WIN));
	tx_info_ = static_cast<u16>(
		std::clamp<s16>(tx_info, 1, LAPM_MAX_INFO));
	rx_info_ = static_cast<u16>(
		std::clamp<s16>(rx_info, 1, LAPM_MAX_INFO));
}

/* V.76's L-ESTABLISH (7.1/V.76): SABME with its user data after a
   sequence reset, T401 for the UA or DM */
void Lapm::open()
{
	reset();
	state_ = ESTAB;
	tx_unnum(cmd_addr_, static_cast<u8>(U_SABME | PF));
	timer_start();
}

/* (see lapm.h) */
void Lapm::set_user_data(bool cmd, const std::vector<u8> &u)
{
	(cmd ? cmd_ud_ : rsp_ud_) = u;
}

/* the end of the call: no rings (tx_pending() is false), nothing kept
   for the DTE, disconnected; safe to repeat, and before any init() */
void Lapm::exit()
{
	sent_info_ = tx_info_frame_ = info_list_ = nullptr;
	tx_ctrl_ = ctrl_list_ = nullptr;
	backlog_.clear();
	state_ = IDLE;
	config_ = false;
}

/* LAPM's turn after the detection phase: our frames to Hdlc, at once at
   the answerer (which waits for the originator's XID and SABME), after
   48 octets of flags at the originator, whose XID goes then
   (negotiate()) */
void Lapm::start()
{
	const bool caller = link_->caller();

	link_->hdlc().set_framer(this, !caller);
	if (caller)
		link_->set_timer(XID_DELAY, Link::Timer::Negotiate);
	link_->push_pending = false;
}

/* the originator's flags are out: its frames go from now on, the first
   of them its XID */
void Lapm::negotiate()
{
	link_->hdlc().enable_tx(true);
	configure();
}

/* we hang up (L-RELEASE, 8.7), in any state: DISC, T401 for its
   answer; no I frame goes from now on, and those held go at the
   release's sequence reset */
void Lapm::disconnect()
{
	state_ = DISC;
	tx_unnum(cmd_addr_, static_cast<u8>(U_DISC | PF));
	timer_start();
}

/* the received characters the DTE did not take, offered again (8.4.7):
   once it has them all, our receiver is no longer busy, which an RR
   command says */
void Lapm::push_rest()
{
	if (state_ != DATA || backlog_.empty() || !backlog_.push(link_))
		return;
	busy_ = false;
	tx_super(cmd_addr_, S_RR, 0);
}


/*
 *    state changes and timers
 *
 */

/* the sequence reset (8.2.4.3): neither side busy, V(S), V(A) and V(R)
   0, the I frames held discarded */
void Lapm::reset()
{
	busy_ = peer_busy_ = false;
	vs_ = va_ = vr_ = vs_hi_ = 0;
	sent_info_ = tx_info_frame_ = info_list_;
}

/* the data phase begins, after a sequence reset: the link is up (once
   in this call or again).  Up again: the compression starts again too
   (C-INIT on L-ESTABLISH, 5.2/V.42bis, 7.5/V.44), as at the other
   end */
void Lapm::connect()
{
	reset();
	state_ = DATA;
	if (was_up_ && !v76_)
		link_->comp_restart();
	was_up_ = true;
	link_->logf("ec: connected.");
	link_->status(Status::Up);
}

/* an XID exchange of ours (L-SETPARM, 8.10.2): no I frame goes until
   its answer, for which T401 runs; in the data phase our receiver is
   busy meanwhile (8.10.1) */
void Lapm::configure()
{
	config_ = true;
	xid_held_.clear();
	if (state_ == DATA) {
		busy_ = true;
		tx_super(cmd_addr_, S_RNR, 1);
	}
	tx_xid(cmd_addr_);
	timer_start();
	if (zstd_last(0))
		link_->set_timer(2 * t401_bits(), Link::Timer::T401);
}

/* T401 (9.2.1), in bits: 2 s (Config::t401_s) at the data pump's rate
   and the time of
   three frames (ours going out, the remote's ahead of its answer, its
   answer, and the pump's delay): of the longest N401 either way in the
   data phase with I frames outstanding, of 64 octets for XID, SABME,
   DISC and the polls.  At V.cvm's few hundred or thousand bit/s 2 s
   alone runs out before an answer can come: the polls go on through
   the data, and a SABME sent again after the remote's UA resets the
   link it has begun */
s32 Lapm::t401_bits() const
{
	s32 rate = link_->tx_rate();
	if (!rate)
		return T401_NO_RATE;
	s32 info = 64;
	if (state_ == DATA && !config_ && vs_ != va_)
		info = std::max<s32>(std::max(tx_info_, rx_info_), 128);
	return link_->config().t401_s * rate + 3 * (info + 8) * 8;
}

/* T401 starts again, the retransmission count from 0 */
void Lapm::timer_start()
{
	rtx_count_ = 0;
	link_->set_timer(t401_bits(), Link::Timer::T401);
}

/* T401 stops, the retransmission count back to 0 */
void Lapm::timer_stop()
{
	rtx_count_ = 0;
	link_->set_timer(0, Link::Timer::None);
}

/* T401 has run out: below N400 retransmissions, the frame that awaits
   an answer once more and T401 again, the count kept (the XID, 8.10.3;
   SABME, 8.3.2.2; DISC, 8.7.3; a poll in the data phase, 8.4.8 a); at
   N400, LAPM fails: a remote that never answered has no LAPM (the
   Link goes on without it), an establishment or release ends
   disconnected, the data phase ends with our DISC (8.4.8 b, 8.4.9);
   while disconnected there is nothing to send again, and T401 stays
   off */
void Lapm::t401_timeout()
{
	if (state_ == IDLE && !config_) {
		rtx_count_ = 0;
		return;
	}
	if (state_ == DATA)
		link_->stats().timeouts++;
	if (rtx_count_ < MAX_RTX) {
		/* the last XID with zstd unanswered (zstd_last()): a new
		   negotiation (8.10.2) with an XID without zstd's private
		   set, T401 and N400 from the start */
		if (zstd_last(rtx_count_)) {
			no_zstd_ = true;
			xid_old_ = static_cast<s16>(rtx_count_ + 1);
			xid_rsp_ = 0;
			link_->logf("ec: XID unanswered: offered without zstd.");
			tx_xid(cmd_addr_);
			timer_start();
			return;
		}
		rtx_count_++;
		if (config_)
			tx_xid(cmd_addr_);
		else if (state_ == ESTAB)
			tx_unnum(cmd_addr_, static_cast<u8>(U_SABME | PF));
		else if (state_ == DISC)
			tx_unnum(cmd_addr_, static_cast<u8>(U_DISC | PF));
		else
			tx_super(cmd_addr_, busy_ ? S_RNR : S_RR, 1);
		link_->set_timer((config_ && zstd_last(rtx_count_) ? 2 : 1) *
				 t401_bits(), Link::Timer::T401);
		return;
	}
	/* a response held after our offer changed, and no other came:
	   it is the last that the remote sent, and we take it */
	if (config_ && !xid_held_.empty() && state_ == IDLE && !was_up_) {
		xid_commit_held();
		return;
	}
	rtx_count_ = 0;
	if (!was_up_ && !v76_ && (config_ || state_ == ESTAB)) {
		link_->logf("no LAPM from the remote: async");
		config_ = false;
		state_ = IDLE;
		/* before the Link's next mode sets its own timer */
		timer_stop();
		link_->detected(false);
		return;
	}
	switch (state_) {
	case ESTAB:
	case DISC:
		link_->logf("ec: no answer to %s: disconnected.",
			    state_ == ESTAB ? "SABME" : "DISC");
		state_ = IDLE;
		link_->status(Status::Released);
		break;
	case DATA:
		link_->logf("ec: no answer to %d polls: release.", MAX_RTX);
		/* our release, not the remote's (ATI11: Protocol
		   failure, not Remote cleardown) */
		link_->stats().failed = true;
		disconnect();
		break;
	case IDLE:
		break;
	}
}


/* whether our XID sent after n retransmissions is the last that offers
   zstd: we negotiate before the link is first up, as the originator,
   with zstd still offered, and the remote's ADP said it has V.42.  An
   older V.42 ignores an XID with zstd's private set (the USRobotics
   Courier answering), so after this XID the offer has no zstd: after
   the first XID, or after V.8 (whose first XIDs a noisy start of the
   line may take) after the second.  Its T401 runs twice as long (9.2.1
   sets no value), so that a late response to it comes before an XID
   with another offer goes: XID responses have no sequence number */
bool Lapm::zstd_last(s16 n) const
{
	const s16 last = link_->detect_far() ? ZSTD_RETRY_V8 - 1 : 0;
	return config_ && !was_up_ && !v76_ && link_->caller() &&
		link_->phase_v42() && link_->cfg().zstd && !no_zstd_ &&
		n >= last;
}


/*
 *    frames to send
 *
 */

/* the control ring's next free slot, queued (to be filled before the
   framer asks for a frame); NULL when seven frames wait already: the
   eighth slot holds the frame going out until the framer asks for the
   next one */
Frame *Lapm::ctrl_frame()
{
	if (ctrl_list_->next == tx_ctrl_) {
		link_->logf("err: ec: control queue full: frame dropped.");
		return nullptr;
	}
	Frame *f = ctrl_list_;
	ctrl_list_ = f->next;
	return f;
}

/* a U frame queued: address addr, control octet ctrl (P/F included);
   on a V.76 DLC our SABME and DISC with the user data set for them,
   our UA and DM with the user data set for answers (set_user_data());
   -1 if the queue is full */
s16 Lapm::tx_unnum(u8 addr, u8 ctrl)
{
	Frame *f = ctrl_frame();
	if (!f)
		return -1;
	f->buf[0] = addr;
	f->buf[1] = ctrl;
	f->size = 2;
	if (!v76_)
		return 0;
	const u8 u = static_cast<u8>(ctrl & ~PF);
	const std::vector<u8> *ud = nullptr;
	if (addr == cmd_addr_ && (u == U_SABME || u == U_DISC))
		ud = &cmd_ud_;
	else if (addr == rsp_addr_ && (u == U_UA || u == U_DM))
		ud = &rsp_ud_;
	if (ud && ud->size() <= LAPM_MAX_INFO) {
		std::copy(ud->begin(), ud->end(), f->buf + 2);
		f->size = static_cast<s16>(2 + ud->size());
	}
	return 0;
}

/* (see lapm.h): in the data phase only */
s16 Lapm::tx_ui(const u8 *info, s16 n)
{
	if (state_ != DATA || n < 0 || n > LAPM_MAX_INFO)
		return -1;
	Frame *f = ctrl_frame();
	if (!f)
		return -1;
	f->buf[0] = cmd_addr_;
	f->buf[1] = U_UI;
	memcpy(f->buf + 2, info, static_cast<size_t>(n));
	f->size = static_cast<s16>(2 + n);
	return 0;
}

/* an S frame queued: address addr, function ctrl, N(R) = V(R) now and
   P/F pf; -1 if the queue is full */
s16 Lapm::tx_super(u8 addr, u8 ctrl, s16 pf)
{
	Frame *f = ctrl_frame();
	if (!f)
		return -1;
	f->buf[0] = addr;
	f->buf[1] = ctrl;
	f->buf[2] = static_cast<u8>(vr_ << 1 | (pf ? 1 : 0));
	f->size = 3;
	return 0;
}

/* our XID (12.2) queued, a command (P 0) or, with our response address,
   a response (F 0), from the Link's configuration and our k and N401:
   a command offers the compression asked for (V.42bis and zstd in the
   private group, V.44 in the user data subfield), a response says what
   was agreed (one algorithm,
   7.3/V.44); -1 if the queue is full */
s16 Lapm::tx_xid(u8 addr)
{
	Frame *f = ctrl_frame();
	if (!f)
		return -1;
	const Config &c = link_->cfg();
	const bool response = addr == rsp_addr_;
	/* Table 11a's directions are the initiator's (its Note 2) */
	const u16 info_i = response ? rx_info_ : tx_info_;
	const u16 info_r = response ? tx_info_ : rx_info_;
	const u16 win_i = response ? rx_win_ : tx_win_;
	const u16 win_r = response ? tx_win_ : rx_win_;
	/* P0 counts from the initiator, for V.42bis and V.44 alike; each
	   set has the directions its compressor may have (Config::comp42,
	   comp44) */
	const s16 dirs42 = c.comp & c.comp42, dirs44 = c.comp & c.comp44;
	const s16 p0 = response ? c.comp & 3 : swap_dirs(c.comp);
	const s16 p0_42 = response ? dirs42 & 3 : swap_dirs(dirs42);
	const s16 p0_44 = response ? dirs44 & 3 : swap_dirs(dirs44);
	const bool v44 = dirs44 && c.v44;
	const bool zstd = c.comp && c.zstd && !(no_zstd_ && !response);
	const bool v42bis = dirs42 && !(response && (c.v44 || c.zstd));
	u8 *p = f->buf, *g;

	*p++ = addr;
	*p++ = U_XID;
	*p++ = FI_GENERAL;
	g = p;
	/* the 32-bit FCS: asked for before the link is first up, agreed
	   to when asked for; later what the link has */
	bool fcs32 = state_ == IDLE && !was_up_ ?
		c.fcs32 && !v76_ && (!response || fcs32_asked_) : fcs32_;
	u32 opt = HDLC_OPT;
	if (fcs32)
		opt = (response ? opt & ~HDLC_OPT_FCS16 : opt) |
			HDLC_OPT_FCS32;
	p = put_param(p + 3, PI_HDLC_OPT, opt, 3);
	p = put_param(p, PI_N401_TX, info_i * 8, 2);
	p = put_param(p, PI_N401_RX, info_r * 8, 2);
	p = put_param(p, PI_K_TX, win_i, 1);
	p = put_param(p, PI_K_RX, win_r, 1);
	put_group(g, GI_PARAM, p);
	if (v42bis || zstd) {
		g = p;
		p += 3;
		if (v42bis) {
			p = put_id(p, PI_V42BIS_SET, "V42");
			p = put_param(p, PI_V42BIS_P0, p0_42, 1);
			p = put_param(p, PI_V42BIS_N2, c.dict_size, 2);
			p = put_param(p, PI_V42BIS_N7, c.max_string, 1);
		}
		if (zstd) {
			p = put_id(p, PI_ZSTD_SET, "ZST");
			p = put_param(p, PI_ZSTD_P0, p0, 1);
			p = put_param(p, PI_ZSTD_WIN,
				      static_cast<u32>(c.zstd_window), 1);
			p = put_param(p, PI_ZSTD_DICT, c.zstd_dict, 4);
		}
		put_group(g, GI_PRIVATE, p);
	}
	/* the Hayes sets (hayes_xid.h) first in the user data subfield,
	   as a Hayes modem has them: in a command when S46 asks for them,
	   in a response when the remote's command had them too */
	bool user = false;
	if (link_->asked().hayes && (!response || hayes_rx_)) {
		*p++ = GI_USER;
		user = true;
		p = hayes_put_sets(p, hayes_offer(link_->asked()));
	}
	if (v44) {
		if (!user)
			*p++ = GI_USER;
		user = true;
		p = put_id(p, PI_V44_SET, "V44");
		p = put_param(p, PI_V44_C0, 0, 1);
		p = put_param(p, PI_V44_P0, p0_44, 1);
		/* T: our encoder, R: our decoder (after XID they can
		   differ) */
		auto rx = [](s32 r, s32 t) { return r < 0 ? t : r; };
		p = put_param(p, PI_V44_P1T, c.v44_codewords, 2);
		p = put_param(p, PI_V44_P1R,
			      rx(c.v44_codewords_r, c.v44_codewords), 2);
		p = put_param(p, PI_V44_P2T, c.v44_max_string, 1);
		p = put_param(p, PI_V44_P2R,
			      rx(c.v44_max_string_r, c.v44_max_string), 1);
		p = put_param(p, PI_V44_P3T, c.v44_history, 2);
		p = put_param(p, PI_V44_P3R,
			      rx(c.v44_history_r, c.v44_history), 2);
	}
	if (mnp_upgrade() && (!response || mnp_agreed_)) {
		if (!user)
			*p++ = GI_USER;
		user = true;
		u8 *pl = p + 1;
		*p++ = PI_MNPI;
		p++;
		*p++ = PI_MNPI_ID;
		*p++ = 4;
		memcpy(p, "MNPI", 4);
		p += 4;
		p += link_->mnp().upgrade_params(p, XID_MNPI_MAX,
						 !response);
		*pl = static_cast<u8>(p - pl - 1);
	}
	if (c.hst && state_ == IDLE && !was_up_) {
		if (!user)
			*p++ = GI_USER;
		p = put_id(p, PI_HST_SET, "HST");
		*p++ = PI_HST_CAP;
		*p++ = 2;
		*p++ = HST_OPTS;
		*p++ = c.hst;
		p = put_param(p, PI_HST_F1, HST_F1, 1);
	}
	f->size = static_cast<s16>(p - f->buf);
	return 0;
}

/* "an I frame can be sent" (8.4.1, 8.4.2.2): the remote is not busy,
   fewer than k frames are outstanding, and one waits to be sent (again,
   after a go back) or is filled now with up to N401 of the DTE's
   characters; 1 if so.  A read error is reported to the Link */
s16 Lapm::tx_info()
{
	if (peer_busy_ || static_cast<u16>(seq_diff(vs_, va_)) >= tx_win_)
		return 0;
	if (tx_info_frame_ != info_list_)
		return 1;
	Frame *f = info_list_;
	s16 n = link_->read_chars(f->buf + 3, static_cast<s16>(tx_info_));
	if (n < 0) {
		link_->logf("err: ec: DTE read error (%d).", n);
		link_->status(Status::Error);
		return 0;
	}
	if (!n)
		return 0;
	f->size = 3 + n;
	info_list_ = f->next;
	return 1;
}

/* the framer's next frame: the oldest control frame waiting, else in
   the data phase (no negotiation going on) an I frame if one can be
   sent, numbered now (N(S) = V(S), which advances, and N(R) = V(R)),
   T401 started if the bit timer is not running; NULL for flags */
Frame *Lapm::next_tx_frame()
{
	if (tx_ctrl_ != ctrl_list_) {
		Frame *f = tx_ctrl_;
		tx_ctrl_ = f->next;
		return f;
	}
	if (state_ != DATA || config_ || !tx_info())
		return nullptr;
	Frame *f = tx_info_frame_;
	f->buf[0] = cmd_addr_;
	f->buf[1] = static_cast<u8>(vs_ << 1);
	f->buf[2] = static_cast<u8>(vr_ << 1);
	vs_ = static_cast<u8>((vs_ + 1) & SEQ_MASK);
	if (seq_diff(vs_, va_) > seq_diff(vs_hi_, va_))
		vs_hi_ = vs_;
	tx_info_frame_ = f->next;
	if (!link_->timer())
		timer_start();
	return f;
}

/* a frame is out: I frames are freed by their acknowledgement, control
   slots by the order of their ring; the last before HST's switch hands
   the call to it */
void Lapm::tx_complete(Frame *f)
{
	(void)f;
	if (hst_pending_ && tx_ctrl_ == ctrl_list_) {
		hst_pending_ = false;
		link_->hst_switch();
	}
	if (mnp_pending_ && tx_ctrl_ == ctrl_list_) {
		mnp_pending_ = false;
		link_->mnp_upgrade(false);
	}
}


/*
 *    received frames
 *
 */

/* a good frame from Hdlc: too short a frame, or an I frame longer than
   our largest information field, dropped (8.1.3, 8.5.4); I and S
   frames as the state allows, U frames in every state; ours is the
   response address of the commands the remote sends */
void Lapm::rx_complete(Frame *f)
{
	if (f->count < 2) {
		link_->logf("err: ec: frame of %d octets dropped.", f->count);
		return;
	}
	const bool cmd = f->buf[0] == rsp_addr_;
	const u8 ctrl = f->buf[1];
	fcs_seen(f, false);
	if ((ctrl & 3) == 3) {
		if (cmd)
			rx_unnum_cmd(f);
		else
			rx_unnum_rsp(f);
		return;
	}
	if (f->count < 3) {
		log_frame("err: ec: I or S frame too short", cmd, f);
		return;
	}
	if (!(ctrl & 1)) {
		if (f->count - 3 > LAPM_MAX_INFO) {
			log_frame("err: ec: I frame too long", cmd, f);
			return;
		}
		if (valid_data_state())
			rx_info(f);
		return;
	}
	if (!valid_data_state())
		return;
	if (cmd)
		rx_super_cmd(f);
	else
		rx_super_rsp(f);
}

/* (see lapm.h) */
bool Lapm::mnp_upgrade() const
{
	const Config &c = link_->cfg();
	return c.mnp && c.mnp10 && c.mnp10_upgrade && !c.sync && !v76_ &&
		state_ == IDLE && !was_up_ && !link_->hst_rate();
}

/* whether an I or S frame is for the data phase: not while disconnected
   (8.8); awaiting establishment, the frame means that the UA answering
   our SABME was lost, so the data phase begins with it (8.3.2.1; T401
   runs on); awaiting release, the link is released at once */
bool Lapm::valid_data_state()
{
	switch (state_) {
	case IDLE:
		return false;
	case ESTAB:
		connect();
		return true;
	case DATA:
		return true;
	case DISC:
		reset();
		state_ = IDLE;
		link_->logf("ec: released (data frame while releasing).");
		link_->status(Status::Released);
		return false;
	}
	return false;
}

/* whether an N(R) is one we can be sent (8.4.3.2): V(A) up to the
   highest V(S) since, the frames sent again after a go back counted
   as sent; else logged, and the frame is to be taken for one with a
   bad FCS: on a noisy line now and then a frame of noise passes the
   16 bit FCS, and its N(R) would acknowledge frames never received */
bool Lapm::nr_ok(u8 nr)
{
	if (seq_diff(nr, va_) <= seq_diff(vs_hi_, va_))
		return true;
	link_->logf("err: ec: N(R) %d past V(S) %d (V(A) %d): frame ignored.",
		    nr, vs_hi_, va_);
	link_->stats().rx_errors++;
	return false;
}

/* the N(R) of an I, RR, RNR or REJ frame (8.4.3.2, nr_ok()): our I
   frames up to N(R) - 1 acknowledged and freed (after a go back, those
   waiting to be sent again too); out of timer recovery T401 stops when
   some were, and starts again while others are outstanding or the
   remote is busy (its polls go on, 8.4.6: the RR that ends the busy
   condition may be lost); how many */
s16 Lapm::ack_info(u8 nr)
{
	const s16 sent = seq_diff(vs_, va_);
	const s16 n = seq_diff(nr, va_);
	for (s16 i = 0; i < n; i++)
		sent_info_ = sent_info_->next;
	va_ = static_cast<u8>((va_ + n) & SEQ_MASK);
	if (n > sent) {
		vs_ = va_;
		tx_info_frame_ = sent_info_;
	}
	if (n && !rtx_count_) {
		timer_stop();
		if (vs_ != va_ || peer_busy_)
			timer_start();
	}
	return n;
}

/* go back N (8.4.4, 8.4.8): in the data phase the frames outstanding
   wait to be sent again from the oldest (with new numbers), before any
   new one, and are counted as sent again; how many */
s16 Lapm::reject_info()
{
	if (state_ != DATA)
		return 0;
	const s16 n = seq_diff(vs_, va_);
	vs_ = va_;
	tx_info_frame_ = sent_info_;
	link_->stats().tx_again += n;
	return n;
}

/* an I frame in the data phase (8.4.2, 8.4.7, 8.5.1): its N(R) first;
   discarded while we are busy (RNR when polled) or out of sequence (one
   REJ until the frame comes, and an RR to a poll meanwhile); else its
   information to the DTE, what it does not take kept (our receiver
   busy until push_rest() delivers it), V(R) on, and an answer at its
   own address unless an I frame about to go acknowledges it; 1 if it
   was taken */
s16 Lapm::rx_info(Frame *f)
{
	const u8 ns = f->buf[1] >> 1, nr = f->buf[2] >> 1;
	const s16 pf = f->buf[2] & 1;

	if (!nr_ok(nr))
		return 0;
	ack_info(nr);
	if (busy_) {
		if (pf)
			tx_super(rsp_addr_, S_RNR, 1);
		return 0;
	}
	if (ns != vr_) {
		if (!reject_) {
			tx_super(rsp_addr_, S_REJ, pf);
			reject_ = true;
		} else if (pf)
			tx_super(rsp_addr_, S_RR, 1);
		return 0;
	}
	reject_ = false;
	if (backlog_.deliver(link_, f->buf + 3,
			     static_cast<s16>(f->count - 3)))
		busy_ = true;
	vr_ = static_cast<u8>((vr_ + 1) & SEQ_MASK);
	if (busy_)
		tx_super(f->buf[0], S_RNR, pf);
	else if (peer_busy_ || pf || !tx_info())
		tx_super(f->buf[0], S_RR, pf);
	return 1;
}

/* an S command in the data phase: RR and REJ clear the remote's busy
   condition, RNR sets it (8.4.6; T401 runs, so that we poll), all
   acknowledge; a REJ out of timer recovery sends from its N(R) again
   (8.4.4 a; in it only the N(R) counts, 8.4.4 c); a poll is answered
   with our receiver's state, and an RR or REJ also when no I frame can
   go to acknowledge it; SREJ was never agreed (8.4.5.1) */
void Lapm::rx_super_cmd(Frame *f)
{
	const u8 nr = f->buf[2] >> 1;
	const s16 pf = f->buf[2] & 1;

	if (!nr_ok(nr))
		return;
	switch (f->buf[1]) {
	case S_RR:
		peer_busy_ = false;
		ack_info(nr);
		break;
	case S_RNR:
		peer_busy_ = true;
		ack_info(nr);
		if (!rtx_count_ && !link_->timer())
			timer_start();
		if (pf)
			tx_super(rsp_addr_, busy_ ? S_RNR : S_RR, 1);
		return;
	case S_REJ:
		link_->stats().naks++;
		peer_busy_ = false;
		ack_info(nr);
		if (!rtx_count_) {
			timer_stop();
			reject_info();
		}
		break;
	case S_SREJ:
		link_->stats().naks++;
		log_frame("err: ec: SREJ", true, f);
		return;
	default:
		log_frame("err: ec: unknown S frame", true, f);
		return;
	}
	if (pf || !tx_info())
		tx_super(rsp_addr_, busy_ ? S_RNR : S_RR, pf);
}

/* an S response in the data phase: with F 1 it ends our timer recovery
   (8.4.8: an RR or RNR sends again what is outstanding; an unsolicited
   one is ignored, Table 9), and an RNR keeps T401 running so that the
   polls go on (8.4.6); a REJ sends again from its N(R) out of timer
   recovery or with F 1 (8.4.4 a, b), else only acknowledges (8.4.4 c) */
void Lapm::rx_super_rsp(Frame *f)
{
	const u8 nr = f->buf[2] >> 1;
	const bool fin = f->buf[2] & 1;

	if (fin && !rtx_count_) {
		log_frame("err: ec: unsolicited final response", false, f);
		return;
	}
	if (!nr_ok(nr))
		return;
	/* (from here on, F 1 means timer recovery) */
	switch (f->buf[1]) {
	case S_RR:
		peer_busy_ = false;
		ack_info(nr);
		if (fin) {
			reject_info();
			timer_stop();
		}
		break;
	case S_RNR:
		peer_busy_ = true;
		ack_info(nr);
		if (fin) {
			reject_info();
			timer_stop();
		}
		if (!rtx_count_)
			timer_start();
		break;
	case S_REJ:
		link_->stats().naks++;
		peer_busy_ = false;
		ack_info(nr);
		if (!rtx_count_ || fin) {
			reject_info();
			timer_stop();
		}
		break;
	case S_SREJ:
		link_->stats().naks++;
		log_frame("err: ec: SREJ", false, f);
		break;
	default:
		log_frame("err: ec: unknown S frame", false, f);
		break;
	}
}

/* a U command, in any state: SABME (re-)establishes and is always
   accepted (8.3.2.1, 8.4.9.1); DISC releases (8.7.2), or gets a DM
   while disconnected (8.8); an XID is answered with what was agreed
   (8.10; once the link has been up, the compression stays as it is,
   rx_xid()); a UI in the data phase is a break (BRK, 8.13) or goes to
   the USRobotics remote feature upgrade (usr_feature.h), as a Courier
   sends its answers in UI commands; TEST (loop-back) is not
   implemented */
void Lapm::rx_unnum_cmd(Frame *f)
{
	const u8 pf = f->buf[1] & PF;

	switch (f->buf[1] & ~PF) {
	case U_SABME:
		/* no XID before the first SABME (7.2.2, 8.3/V.42: the
		   originator may omit the negotiation): V.42's defaults */
		if (state_ == IDLE && !was_up_ && !xid_done_ && !v76_)
			xid_defaults();
		fcs_seen(f, true);
		connect();
		tx_unnum(rsp_addr_, static_cast<u8>(U_UA | pf));
		timer_stop();
		break;
	case U_DISC:
		if (state_ == IDLE) {
			tx_unnum(rsp_addr_, static_cast<u8>(U_DM | PF));
			break;
		}
		reset();
		state_ = IDLE;
		tx_unnum(rsp_addr_, static_cast<u8>(U_UA | pf));
		timer_stop();
		link_->logf("ec: released by the remote.");
		link_->status(Status::Released);
		break;
	case U_XID:
		/* an XID command that we cannot read, before the link is
		   first up: our response and the link have V.42's
		   defaults */
		if (!rx_xid(f, false) && state_ == IDLE && !was_up_ && !v76_)
			xid_defaults();
		if (xid_bad_) {
			xid_error();
			break;
		}
		tx_xid(rsp_addr_);
		/* MNP 10 agreed: MNP once the response is out */
		if (mnp_agreed_) {
			mnp_pending_ = true;
			break;
		}
		/* agreed: either FCS until the SABME says which */
		if (state_ == IDLE && !was_up_) {
			fcs32_ = fcs32_asked_ && link_->cfg().fcs32 && !v76_;
			if (!v76_)
				link_->hdlc().set_rx_fcs(fcs32_ ?
					RX_FCS16 | RX_FCS32 : RX_FCS16);
		}
		break;
	case U_UI:
		if (state_ != DATA)
			break;
		if (f->count >= 3 && (f->buf[2] & 0x7f) == UI_BRK)
			rx_break(f->buf + 2, static_cast<s16>(f->count - 2), pf);
		else
			link_->usr_rx(f->buf + 2, static_cast<s16>(f->count - 2));
		break;
	case U_TEST:
		break;
	default:
		log_frame("err: ec: unknown U frame", true, f);
		break;
	}
}

/* a U response: UA completes an establishment or release; DM with F 1
   answers our SABME or DISC (or a poll, in timer recovery) and ends
   the link; DM with F 0 asks for the link while it has not been up in
   this call (8.8, Table 9), and ends the data phase (8.4.9.1); the
   XID answering ours ends the negotiation, then the establishment
   begins (or, in the data phase, our receiver is free again); a UI
   goes to the remote feature upgrade as a command's does; FRMR ends
   the data phase (8.5.6, rx_frmr()) and is ignored at other times */
void Lapm::rx_unnum_rsp(Frame *f)
{
	const bool fin = f->buf[1] & PF;

	switch (f->buf[1] & ~PF) {
	case U_UA:
		if (state_ == ESTAB) {
			connect();
			timer_stop();
		} else if (state_ == DISC)
			release(true);
		break;
	case U_DM:
		if (fin) {
			if (state_ == ESTAB || state_ == DISC)
				release(true);
			else if (state_ == DATA && rtx_count_)
				release(false);
		} else if (state_ == IDLE && !was_up_ && link_->hst_rate() &&
			   !link_->caller()) {
			/* HST both ways: the originator's DM, where LAPM
			   would establish, is the Courier's turn to HST */
			link_->hst_switch();
		} else if (state_ == IDLE && !was_up_ && !hst_pending_) {
			/* our XID sent again: the remote may have agreed
			   to an earlier one in a response that we did not
			   get (Appendix III.3/V.42), so we cannot know its
			   parameters */
			if (config_ && rtx_count_ && !v76_) {
				config_ = false;
				link_->logf("ec: DM after our XID was sent "
					    "again: parameters not known.");
				release(true);
				break;
			}
			/* else the remote agreed to nothing: V.42's
			   defaults */
			if (!xid_done_ && !v76_)
				xid_defaults();
			config_ = false;
			establish();
		} else if (state_ == DATA)
			release(false);
		break;
	case U_XID:
		rx_xid_rsp(f);
		break;
	case U_UI:
		if (state_ == DATA)
			link_->usr_rx(f->buf + 2, static_cast<s16>(f->count - 2));
		break;
	case U_FRMR:
		if (state_ == DATA)
			rx_frmr(f);
		break;
	default:
		log_frame("err: ec: unknown U frame", false, f);
		break;
	}
}

/* the link's end: sequence reset, disconnected, Released (T401 stopped
   if stop_t401) */
void Lapm::release(bool stop_t401)
{
	reset();
	state_ = IDLE;
	if (stop_t401)
		timer_stop();
	link_->logf("ec: released.");
	link_->status(Status::Released);
}

/* an FRMR f in the data phase: the remote found a frame of ours that
   sending again cannot mend (8.2.4.12), and the connection terminates
   (8.5.6, 8.4.9.2: disconnected, no DISC), a protocol failure.  Its
   information field (Figure 10: the rejected control field, V(S),
   V(R) and W, X, Y, Z) is logged */
void Lapm::rx_frmr(const Frame *f)
{
	char hex[5 * 3 + 1] = "";
	const s16 n = std::min<s16>(static_cast<s16>(f->count - 2), 5);

	for (s16 i = 0; i < n; i++)
		snprintf(hex + 3 * i, sizeof(hex) - 3 * i, " %02x",
			 f->buf[2 + i]);
	link_->logf("err: ec: FRMR%s: release.", hex);
	link_->stats().failed = true;
	release(true);
}

/* L-ESTABLISH (8.3): SABME after a sequence reset, T401 for the UA */
void Lapm::establish()
{
	reset();
	state_ = ESTAB;
	tx_unnum(cmd_addr_, static_cast<u8>(U_SABME | PF));
	timer_start();
}

/* whether an XID response that comes now can answer an XID that we
   sent before our offer changed (#310).  XID responses have no
   sequence number, but the remote answers each XID command once at
   most, and in the sequence of the commands: of the responses after
   the change, only the first xid_old_ can answer an earlier offer.
   Before the link is first up only */
bool Lapm::xid_unsure() const
{
	return no_zstd_ && state_ == IDLE && !was_up_ && !v76_ &&
		xid_rsp_ <= xid_old_;
}

/* the remote's XID response f to our XID.  One that names zstd after
   our offer changed is stale: ignored.  One that can still answer the
   earlier offer (xid_unsure()) is held, and our XID goes again at
   once with T401 from the start (counted against N400): its response
   comes after those to the earlier offer.  A later response replaces
   the held one.  Else (or after N400 retransmissions) the response
   settles the negotiation (xid_commit()) */
void Lapm::rx_xid_rsp(Frame *f)
{
	if (!config_)
		return;
	if (no_zstd_ && state_ == IDLE && !was_up_)
		xid_rsp_++;
	/* the answer to an XID from before our offer changed: T401
	   runs on for the answer to the current one */
	if (xid_stale(f)) {
		link_->logf("ec: XID response with zstd after our "
			    "offer without it: ignored.");
		return;
	}
	if (xid_unsure() && rtx_count_ < MAX_RTX && f->count >= 3 &&
	    f->buf[2] == FI_GENERAL) {
		xid_held_.assign(f->buf, f->buf + f->count);
		link_->logf("ec: XID response %d after our offer changed "
			    "(%d sent before): it can answer the earlier "
			    "offer, held; XID sent again.", xid_rsp_, xid_old_);
		rtx_count_++;
		tx_xid(cmd_addr_);
		link_->set_timer(t401_bits(), Link::Timer::T401);
		return;
	}
	xid_commit(f);
}

/* the held XID response settles the negotiation (xid_commit()): no
   later response came before N400 */
void Lapm::xid_commit_held()
{
	std::vector<u8> held;
	held.swap(xid_held_);
	Frame h{};
	h.buf = held.data();
	h.count = h.size = static_cast<s16>(held.size());
	link_->logf("ec: no other XID response: the held one taken.");
	xid_commit(&h);
}

/* the XID response f settles our negotiation: read (rx_xid()), then
   the establishment begins (or, in the data phase, our receiver is
   free again); before the link is first up, one that we cannot read
   ends the link */
void Lapm::xid_commit(Frame *f)
{
	xid_held_.clear();
	/* a response that we cannot read, before the link is first
	   up: we do not know what the remote agreed */
	if (!rx_xid(f, true) && state_ == IDLE && !was_up_ &&
	    !v76_) {
		config_ = false;
		link_->logf("ec: XID response not read: release.");
		release(true);
		return;
	}
	if (xid_bad_) {
		config_ = false;
		xid_error();
		return;
	}
	config_ = false;
	timer_stop();
	/* HST both ways: a DM (F 0) as the Courier sends, then HST,
	   where the SABME goes */
	if (mnp_agreed_) {
		/* MNP 10 agreed: the LRs' confirmation next */
		mnp_agreed_ = false;
		link_->mnp_upgrade(true);
		return;
	}
	if (state_ == IDLE && !was_up_ && link_->hst_rate()) {
		/* (with the 16-bit FCS: the 32-bit one is from the
		   SABME on) */
		link_->hdlc().set_tx_fcs32(false);
		tx_unnum(rsp_addr_, U_DM);
		hst_pending_ = true;
	} else if (state_ == IDLE)
		establish();
	else if (state_ == DATA) {
		busy_ = false;
		tx_super(cmd_addr_, S_RR, 0);
	}
}

/* the remote's XID (a response to ours, or a command), read (12.2.2;
   what we do not know is passed over, and nothing past the frame's
   end): k and N401 settled by 9.2.3 and 9.2.4, the compression it asks
   for (V.42bis's private parameters, V.44's user data subfield) to
   the Link, which decides; nothing without the general purpose
   format; false if it has no such format */
bool Lapm::rx_xid(Frame *f, bool response)
{
	const u8 *x = f->buf + 2;
	const s16 len = f->count - 2;

	if (len < 1 || x[0] != FI_GENERAL) {
		link_->logf("ec: XID %s without parameters.",
			    response ? "response" : "command");
		return false;
	}
	if (state_ == IDLE && !was_up_)
		xid_done_ = true;
	Config r;
	bool hdlc32 = false;
	s16 p0 = 0;
	s32 v44_p0 = 0, zstd_p0 = 0;
	bool v44_set = false, zstd_set = false, hst_set = false;
	const u8 *mnpi = nullptr;
	s16 mnpi_len = 0;
	HayesSetParser hayes;
	u8 hst_opts = 0, hst_rates = 0;
	r.zstd_dict = 0;
	r.zstd_window = ZSTD_WINDOW_LOG;
	r.dict_size = V42BIS_DFLT_N2;
	r.max_string = V42BIS_DFLT_N7;
	/* V.44's parameters that the XID does not have: the defaults */
	s32 p1t = -1, p1r = -1, p2t = -1, p2r = -1, p3t = -1, p3r = -1;
	/* Table 11a's directions are the initiator's (its Note 2): ours
	   when this answers our command */
	u16 &info_i = response ? tx_info_ : rx_info_;
	u16 &info_r = response ? rx_info_ : tx_info_;
	u16 &win_i = response ? tx_win_ : rx_win_;
	u16 &win_r = response ? rx_win_ : tx_win_;

	auto param = [&](u8 pi, const u8 *pv, s16 pl) {
		const u32 v = get_be(pv, pl);
		switch (pi) {
		case PI_HDLC_OPT:
			/* bit position 17: the third octet's low-order bit */
			hdlc32 = pl >= 3 && pv[2] & 1;
			break;
		case PI_N401_TX:
			info_i = settle(info_i, v / 8, LAPM_DFLT_INFO);
			break;
		case PI_N401_RX:
			info_r = settle(info_r, v / 8, LAPM_DFLT_INFO);
			break;
		case PI_K_TX:
			win_i = settle(win_i, v, LAPM_DFLT_WIN);
			break;
		case PI_K_RX:
			win_r = settle(win_r, v, LAPM_DFLT_WIN);
			break;
		}
	};
	auto priv = [&](u8 pi, const u8 *pv, s16 pl) {
		const s32 v = bounded(get_be(pv, pl));
		switch (pi) {
		case PI_ZSTD_SET:
			zstd_set = pl == 3 && !memcmp(pv, "ZST", 3);
			break;
		case PI_ZSTD_P0:
			zstd_p0 = v;
			break;
		case PI_ZSTD_WIN:
			r.zstd_window = static_cast<s16>(std::min<s32>(v, 31));
			break;
		case PI_ZSTD_DICT:
			r.zstd_dict = get_be(pv, pl);
			break;
		case PI_V42BIS_P0:
			p0 = static_cast<s16>(get_le(pv, pl) & 3);
			break;
		case PI_V42BIS_N2:
			r.dict_size = bounded(get_be(pv, pl));
			break;
		case PI_V42BIS_N7:
			r.max_string = bounded(get_be(pv, pl));
			break;
		}
	};
	auto user = [&](u8 pi, const u8 *pv, s16 pl) {
		const s32 v = bounded(get_be(pv, pl));
		hayes.param(pi, pv, pl);
		switch (pi) {
		case PI_V44_SET:
			v44_set = pl == 3 && !memcmp(pv, "V44", 3);
			break;
		case PI_V44_P0:
			v44_p0 = v;
			break;
		case PI_V44_P1T:
			p1t = v;
			break;
		case PI_V44_P1R:
			p1r = v;
			break;
		case PI_V44_P2T:
			p2t = v;
			break;
		case PI_V44_P2R:
			p2r = v;
			break;
		case PI_V44_P3T:
			p3t = v;
			break;
		case PI_V44_P3R:
			p3r = v;
			break;
		case PI_HST_SET:
			/* (PI_MNPI's too) */
			if (pl == 3 && !memcmp(pv, "HST", 3))
				hst_set = true;
			else if (pl >= 6 && pv[0] == PI_MNPI_ID &&
				 pv[1] == 4 && !memcmp(pv + 2, "MNPI", 4)) {
				mnpi = pv + 6;
				mnpi_len = static_cast<s16>(pl - 6);
			}
			break;
		case PI_HST_CAP:
			if (pl == 2) {
				hst_opts = pv[0];
				hst_rates = pv[1];
			}
			break;
		}
	};

	for_each_group(x, len, param, priv, user);

	/* V.44: T is the direction of the remote's encoder, R of its
	   decoder, in a command and in a response (7.4/V.44) */
	r.v44_codewords = p1t >= 0 ? p1t : V44_DFLT_P1;
	r.v44_codewords_r = p1r >= 0 ? p1r : V44_DFLT_P1;
	r.v44_max_string = p2t >= 0 ? p2t : V44_DFLT_P2;
	r.v44_max_string_r = p2r >= 0 ? p2r : V44_DFLT_P2;
	r.v44_history = p3t >= 0 ? p3t : 3 * r.v44_codewords;
	r.v44_history_r = p3r >= 0 ? p3r : 3 * r.v44_codewords_r;

	/* V.44 when its set is named and it asks for a direction: its P0
	   then says which.  Each set's P0 gives the directions offered (or
	   agreed) for its algorithm alone (Config::comp42, comp44) */
	r.v44 = v44_set && v44_p0;
	const s16 p0_42 = p0, p0_44 = r.v44 ? static_cast<s16>(v44_p0 & 3) : 0;
	r.comp42 = response ? swap_dirs(p0_42) : p0_42;
	r.comp44 = response ? swap_dirs(p0_44) : p0_44;
	if (r.v44)
		p0 = static_cast<s16>(p0 | p0_44);
	/* zstd likewise (a response that names it has only it) */
	r.zstd = zstd_set && zstd_p0;
	if (r.zstd)
		p0 = zstd_p0 & 3;
	/* -K1 both: the MNP parameters agreed as an LR's (the responder's
	   MNP from its start) */
	mnp_agreed_ = false;
	if (mnpi && mnp_upgrade()) {
		link_->mnp().start(response);
		mnp_agreed_ = link_->mnp().upgrade_rx(mnpi, mnpi_len,
						      response);
		link_->logf("ec: XID %s with MNP's parameters: %s.",
			    response ? "response" : "command",
			    mnp_agreed_ ? "MNP 10 from now on" :
			    "not agreed, V.42 on");
	}
	r.comp = response ? swap_dirs(p0) : p0;
	r.hst = hst_set && (hst_opts & 1) ? hst_rates : 0;
	/* the Hayes sets: kept for our response, and to the Link */
	r.hayes_rx = hayes.sets();
	hayes_rx_ = r.hayes_rx.hmp;
	if (hayes_rx_)
		link_->logf("ec: XID %s with the Hayes sets: AFT %02x/%02x, "
			    "HMP %02x/%02x.", response ? "response" : "command",
			    r.hayes_rx.aft_p1, r.hayes_rx.aft_p2,
			    r.hayes_rx.hmp_p1, r.hayes_rx.hmp_p2);
	r.tx_win = static_cast<s16>(tx_win_);
	r.rx_win = static_cast<s16>(rx_win_);
	r.tx_info = static_cast<s16>(tx_info_);
	r.rx_info = static_cast<s16>(rx_info_);
	r.ec = r.detect = true;
	/* the 32-bit FCS, before the link is first up: a command asks for
	   it; a response to ours that asked agrees, and our frames carry
	   it from the SABME on, while either may come back until the
	   first FCS-32 does */
	if (state_ == IDLE && !was_up_ && !v76_) {
		if (!response) {
			fcs32_asked_ = hdlc32;
		} else {
			fcs32_ = hdlc32 && link_->cfg().fcs32;
			link_->hdlc().set_tx_fcs32(fcs32_);
			link_->hdlc().set_rx_fcs(fcs32_ ?
				RX_FCS16 | RX_FCS32 : RX_FCS16);
		}
	}
	r.fcs32 = response ? fcs32_ : hdlc32;
	/* once the link has been up, k and N401 only: the compression
	   stays as agreed, as our response says, and the coders at the
	   two ends go on as they are (Table 11b note 3: a parameter
	   absent after the establishment keeps its value) */
	if (was_up_) {
		xid_bad_ = false;
		link_->logf("ec: XID %s after the link was up: k %u/%u, "
			    "N401 %u/%u, the compression as agreed.",
			    response ? "response" : "command", tx_win_,
			    rx_win_, tx_info_, rx_info_);
		return true;
	}
	link_->logf("ec: XID %s: compression %d%s, k %u/%u, N401 %u/%u%s.",
		    response ? "response" : "command", r.comp,
		    r.zstd ? (r.v44 ? " (zstd, V.44)" : " (zstd)") :
		    r.v44 ? " (V.44)" : "", tx_win_, rx_win_, tx_info_,
		    rx_info_, r.fcs32 ? ", FCS-32" : "");
	xid_bad_ = !link_->update_config(r);
	return true;
}

/* no XID agreed before the link is first up (the remote sent its SABME
   or DM without one, or an XID command that we cannot read): V.42's
   defaults (9.2), the same at the two ends: no compression (V.42bis,
   V.44, zstd, ADC), no Hayes sets, no MNP 10, the 16-bit FCS, k 15 and
   N401 128 */
void Lapm::xid_defaults()
{
	Config r;
	xid_done_ = true;
	fcs32_asked_ = fcs32_ = false;
	hayes_rx_ = false;
	mnp_agreed_ = false;
	tx_win_ = rx_win_ = LAPM_DFLT_WIN;
	tx_info_ = rx_info_ = LAPM_DFLT_INFO;
	link_->hdlc().set_tx_fcs32(false);
	link_->hdlc().set_rx_fcs(RX_FCS16);
	r.comp = r.comp42 = r.comp44 = 0;
	r.v44 = r.zstd = false;
	r.hst = 0;
	r.fcs32 = false;
	r.tx_win = r.rx_win = LAPM_DFLT_WIN;
	r.tx_info = r.rx_info = LAPM_DFLT_INFO;
	r.ec = r.detect = true;
	link_->logf("ec: no XID agreed: V.42's defaults.");
	link_->update_config(r);
}

/* a BRK message (8.13.3.2, 12.3.1) in the UI command x (n octets, P
   pf): a new one (N(SB) = V(RB)) is logged (the DTE interface has no
   break signal) and V(RB) is complemented; a destructive one (D 1)
   resets the link's state (Table 5, note a): the data not yet
   delivered and not yet sent is discarded, the sequence variables are
   0 and the compression starts again, as at the sender.  The BRKACK
   with N(RB) = V(RB) and F = P answers new and repeated BRKs alike */
void Lapm::rx_break(const u8 *x, s16 n, u8 pf)
{
	if ((x[0] >> 7) == vrb_) {
		const bool discard = n >= 2 && (x[1] & 0x80);
		const bool expedited = n >= 2 && (x[1] & 0x40);
		const unsigned ms = n >= 3 ? x[2] * 10u : 0;
		link_->logf("ec: break (%s, %s, %u ms): not passed to the "
			    "DTE.", discard ? "destructive" : "non-destructive",
			    expedited ? "expedited" : "in sequence", ms);
		vrb_ ^= 1;
		if (discard) {
			reset();
			backlog_.clear();
			timer_stop();
			link_->comp_restart();
		}
	}
	Frame *f = ctrl_frame();
	if (!f)
		return;
	f->buf[0] = rsp_addr_;
	f->buf[1] = static_cast<u8>(U_UI | pf);
	f->buf[2] = static_cast<u8>(vrb_ << 7 | UI_BRKACK);
	f->size = 3;
}

/* a procedural error in the remote's XID before the link is first up
   (a compression parameter less than its minimum, 5.1/V.42bis,
   7.4/V.44; later the compression stays as agreed, rx_xid()): the
   connection stops, no response and no SABME, and V.42's defaults for
   a SABME that comes after it */
void Lapm::xid_error()
{
	xid_bad_ = false;
	link_->logf("err: ec: XID with a compression parameter out of "
		    "range: procedural error, release.");
	/* no XID agreed: if a SABME comes after all, the link has no
	   compression (V.42's defaults), not what we asked for */
	if (!was_up_ && !v76_)
		xid_defaults();
	reset();
	state_ = IDLE;
	timer_stop();
	link_->status(Status::Released);
}

/* whether the XID response f answers an XID of ours from before our
   offer changed: it names zstd's private set after we offered it no
   more (XID frames have no sequence number) */
bool Lapm::xid_stale(const Frame *f) const
{
	const u8 *x = f->buf + 2;
	const s16 len = f->count - 2;
	bool zstd = false;

	if (!no_zstd_ || len < 1 || x[0] != FI_GENERAL)
		return false;
	auto none = [](u8, const u8 *, s16) {};
	auto priv = [&](u8 pi, const u8 *pv, s16 pl) {
		if (pi == PI_ZSTD_SET && pl == 3 && !memcmp(pv, "ZST", 3))
			zstd = true;
	};
	for_each_group(x, len, none, priv, none);
	return zstd;
}

/* the FCS of a received frame f, while the 32-bit FCS is agreed and
   Hdlc takes either: at the answerer the SABME's (sabme) says which
   the link has from now on, both ways (8.10.2); at the originator, the
   first frame with an FCS-32 ends the 16-bit checks */
void Lapm::fcs_seen(const Frame *f, bool sabme)
{
	if (v76_ || !fcs32_)
		return;
	Hdlc &h = link_->hdlc();
	if (h.rx_fcs() != (RX_FCS16 | RX_FCS32))
		return;
	if (link_->caller()) {
		if (f->fcs32) {
			h.set_rx_fcs(RX_FCS32);
			link_->logf("ec: FCS-32 both ways.");
		}
		return;
	}
	if (!sabme)
		return;
	fcs32_ = f->fcs32;
	h.set_tx_fcs32(fcs32_);
	h.set_rx_fcs(fcs32_ ? RX_FCS32 : RX_FCS16);
	link_->logf("ec: SABME with an FCS-%d: it both ways.",
		    fcs32_ ? 32 : 16);
}

/* a line about the frame f (a command, or a response): title, then its
   length and first octets */
void Lapm::log_frame(const char *title, bool cmd, const Frame *f)
{
	char hex[3 * 3 + 1] = "";
	const s16 n = std::min<s16>(f->count, 3);

	for (s16 i = 0; i < n; i++)
		snprintf(hex + 3 * i, sizeof(hex) - 3 * i, " %02x", f->buf[i]);
	link_->logf("%s (%s, %d octets):%s.", title,
		    cmd ? "command" : "response", f->count, hex);
}

} // namespace dlink
