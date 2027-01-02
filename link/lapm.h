/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    lapm.h - V.42 LAPM: the error correcting protocol over HDLC frames
 *
 *    Modulo 128 sequence numbers, windows of up to 15 frames of up to
 *    128 octets, REJ recovery (no SREJ), parameter negotiation in XID
 *    (with V.42bis's private parameters and the 32-bit FCS), T401
 *    counted in transmitted bits (2 s at the data pump's rate).
 *
 */

#ifndef DMODEM_LINK_LAPM_H
#define DMODEM_LINK_LAPM_H


#include <vector>

#include "backlog.h"
#include "dm_types.h"
#include "hdlc.h"

namespace dlink {

enum {
	LAPM_MAX_WIN = 15,      /* the largest window we offer */
	LAPM_MAX_INFO = 128,    /* the largest information field */
	LAPM_XID_ROOM = 256,    /* a control frame's octets: our XID with
				   all that it can offer (XID_MAX) */
	LAPM_DFLT_WIN = 15,     /* the defaults of V.42 */
	LAPM_DFLT_INFO = 128,
};

class Lapm : public Framer, public LinkProto {
public:
	/* a call: our windows (frames) and information fields (octets) */
	void init(Link *link, s16 tx_win, s16 rx_win, s16 tx_info,
		  s16 rx_info);
	/* the end of the call: no frame lists */
	void exit();
	/* the link is up at the bit level */
	void start();
	/* we hang up: DISC */
	void disconnect() override;
	/* characters the DTE did not take: try again */
	void push_rest() override;
	/* V.76 (v76.h): this LAPM is a DLC of the multiplexer, which
	   hands it its frames: the DLCI, our role (the initiator's
	   commands have C/R 1), its windows and information fields */
	void set_dlc(u8 dlci, bool initiator, s16 tx_win, s16 rx_win,
		     s16 tx_info, s16 rx_info);
	/* V.76's L-ESTABLISH: SABME, T401 for its answer */
	void open();
	/* V.76: the user data of our SABME and DISC (cmd), or of the UA or
	   DM answering the remote's */
	void set_user_data(bool cmd, const std::vector<u8> &u);
	/* in the data phase */
	bool up() const { return state_ == DATA; }
	/* a UI command with the n octets of info (the USRobotics remote
	   feature upgrade, usr_feature.h); -1 if it cannot go */
	s16 tx_ui(const u8 *info, s16 n);
	/* I frames not sent yet or not acknowledged */
	bool tx_pending() const override {
		return sent_info_ && info_list_ && sent_info_ != info_list_;
	}

	/* the HDLC framer's side */
	Frame *next_tx_frame() override;
	void tx_complete(Frame *f) override;
	void rx_complete(Frame *f) override;

	/* the bit timers (Link::Timer::T401, Negotiate) */
	void t401_timeout();
	void negotiate();

private:
	enum State { IDLE, ESTAB, DATA, DISC };
	enum {
		INFO_FRAMES = LAPM_MAX_WIN + 1,
		CTRL_FRAMES = 8,
		MAX_RTX = 5,            /* N400 */
		/* after V.8: the retransmission from which our XID offers
		   no zstd (the third XID) */
		ZSTD_RETRY_V8 = 2,
	};
	/* a frame and its N octets */
	template <s16 N>
	struct SlotOf {
		Frame frame;
		u8 buf[N];
	};
	using Slot = SlotOf<4 + LAPM_MAX_INFO>;
	/* (a control frame can be our XID) */
	using CtrlSlot = SlotOf<LAPM_XID_ROOM>;

	void reset();
	void connect();
	void configure();
	s32 t401_bits() const;
	void timer_start();
	void timer_stop();
	Frame *ctrl_frame();
	s16 tx_unnum(u8 addr, u8 ctrl);
	s16 tx_super(u8 addr, u8 ctrl, s16 pf);
	s16 tx_xid(u8 addr);
	bool zstd_last(s16 n) const;
	bool rx_xid(Frame *f, bool response);
	void xid_defaults();
	void xid_error();
	void rx_break(const u8 *x, s16 n, u8 pf);
	bool xid_stale(const Frame *f) const;
	bool xid_unsure() const;
	void rx_xid_rsp(Frame *f);
	void xid_commit(Frame *f);
	void xid_commit_held();
	void establish();
	void release(bool stop_t401);
	void rx_frmr(const Frame *f);
	void fcs_seen(const Frame *f, bool sabme);
	s16 tx_info();
	s16 reject_info();
	bool nr_ok(u8 nr);
	s16 ack_info(u8 nr);
	s16 rx_info(Frame *f);
	void rx_super_cmd(Frame *f);
	void rx_super_rsp(Frame *f);
	void rx_unnum_cmd(Frame *f);
	void rx_unnum_rsp(Frame *f);
	bool valid_data_state();
	/* the call may become MNP 10 by XID (-K1): MNP and MNP 10 offered,
	   before LAPM is first up, not a DLC of V.76's, not synchronous */
	bool mnp_upgrade() const;
	void log_frame(const char *title, bool cmd, const Frame *f);

	Link *link_ = nullptr;
	State state_ = IDLE;
	bool config_ = false;   /* an XID exchange is going on */
	bool was_up_ = false;   /* LAPM has been up in this call */
	bool reject_ = false;
	bool busy_ = false;     /* we cannot take more */
	bool peer_busy_ = false;
	bool v76_ = false;      /* a DLC of V.76's multiplexer */
	bool hst_pending_ = false;      /* to HST once our frames are out */
	/* -K1: the remote's XID carried MNP's LR parameters and they agreed
	   (our response carries ours), and to MNP once it is out */
	bool mnp_agreed_ = false, mnp_pending_ = false;
	/* the 32-bit FCS: asked for by the remote's XID command, agreed by
	   the XID exchange */
	bool fcs32_asked_ = false, fcs32_ = false;
	/* our XID offers no zstd: its first went unanswered after the
	   remote's ADP (an older V.42 ignores an XID with the private
	   set: the Courier) */
	bool no_zstd_ = false;
	/* after our offer changed (no_zstd_): the XIDs sent with the
	   earlier offer (their responses can still come), the XID
	   responses received since, and the last of them held
	   (xid_unsure()) */
	s16 xid_old_ = 0, xid_rsp_ = 0;
	std::vector<u8> xid_held_;
	/* the parameters are settled before the link is first up: by an
	   XID that we could read, or by the defaults of V.42 */
	bool xid_done_ = false;
	/* the remote's last XID had a procedural error (xid_error()) */
	bool xid_bad_ = false;
	/* the break receive state variable V(RB) (8.13.2.3): 0 or 1 */
	u8 vrb_ = 0;
	/* the remote's XID had the Hayes HMP set (hayes_xid.h): our
	   response has the Hayes sets too */
	bool hayes_rx_ = false;
	std::vector<u8> cmd_ud_, rsp_ud_;
	u8 cmd_addr_ = 0, rsp_addr_ = 0;
	u8 vs_ = 0, va_ = 0, vr_ = 0;
	u8 vs_hi_ = 0;                  /* the highest V(S) since V(A) */
	s16 rtx_count_ = 0;
	u16 tx_win_ = 0, rx_win_ = 0, tx_info_ = 0, rx_info_ = 0;
	/* rings of frames: info frames from sent (not acknowledged) over
	   tx (not sent) to info_list (free); control frames from tx_ctrl
	   (not sent) to ctrl_list (free) */
	Frame *sent_info_ = nullptr, *tx_info_frame_ = nullptr;
	Frame *info_list_ = nullptr;
	Frame *tx_ctrl_ = nullptr, *ctrl_list_ = nullptr;
	/* received characters the DTE has not taken */
	DteBacklog<LAPM_MAX_INFO> backlog_;
	Slot info_buf_[INFO_FRAMES];
	CtrlSlot ctrl_buf_[CTRL_FRAMES];
};

} // namespace dlink

#endif
