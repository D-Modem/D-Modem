/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    fax_class2.cpp - T.32 service class 2.0, and the class 2 of the
 *                   older EIA/TIA-592 draft (SP-2388) as fax programs
 *                   have it, for the modem core: FAX2_create,
 *                   FAX2_process, FAX2_command (+FDT, +FDR, +FET, +FKS)
 *
 *    The modem runs T.30 itself (t30.cpp, paced by this engine as its
 *    host), and the DTE has the pages in T.4 MH with EOLs:
 *
 *    Sending (ATD): +FCO, +FCI:"<CSI>", +FIS:<DIS> and OK once the DIS
 *    came.  +FDT: the DCS with +FIS's resolution, rate and ECM, the
 *    training; +FCS:<DCS> and CONNECT once the CFR came (class 2: and an
 *    XON); the page, <DLE> shielded, ends with <DLE><ETX>: OK.  +FET=0
 *    (another page: MPS), 1 (EOM) or 2 (the last: EOP): +FPS:1,... once
 *    the MCF came, +FHS:00 after the last, OK.
 *
 *    Receiving (ATA): +FCO, +FTI:"<TSI>", +FCS:<DCS> and OK once the CFR
 *    went out.  +FDR: CONNECT, the page once the DTE sent DC2 (or a
 *    second went by), <DLE><ETX>, +FPS:1,<lines>,0,0,0, +FET:<0, 1 or
 *    2>, OK; after the last page +FHS:00 and OK.  The pages are taken
 *    whole and confirmed (MCF) as they come, whatever the DTE does; it
 *    has them in its time.
 *
 *    Class 2.0 also ends a page with <DLE><ppm> (',' MPS, ';' EOM, '.'
 *    EOP: OK, or +FHS:00 and OK, once the remote answered, no +FPS),
 *    and gives +FIS/+FTC, +FCS and the identities as +FNR says.
 *
 *    Class 2 says +FCON, +FCSI, +FDIS, +FDCS, +FTSI, +FPTS and +FHNG
 *    instead, and its hangup codes in decimal.  The data is MH whatever
 *    the remote used (MR, ECM: this end decodes and codes it again), its
 *    bit order +FBO's (0: the first bit of an octet its lowest).
 *
 *    Polling: answering with +FLP=1, a DTC has ATA report +FCO,
 *    +FPI:"<CIG>", +FTC:<DTC> and OK, and the pages go as when sending
 *    (+FDT, +FET).  Calling, a DIS that offers a document adds +FPO, and
 *    +FDR then polls (CIG, DTC): +FTI, +FCS, CONNECT and the pages as
 *    when receiving.  The line may be T.38 from any point
 *    (FAX2_t38_start()).
 *
 *    Class 6 is ZyXEL's own fax mode (+FCLASS=6, docs/proprietary/zyxel-fax.md):
 *    no +F commands.  Sending (ATD): the DCS goes at once, and once the
 *    CFR came, CONNECT FAX/S<rate>V<n>T0R0L2C7P<the CSI>; the DTE's
 *    data is MH as it is (no <DLE> codes), the first bit of an octet
 *    its lowest, an RTC after each page; the DTE silent for 2 s ends
 *    the document (ZyXEL: RTS off).  Receiving (ATA): CONNECT FAX/...
 *    with the TSI, then each page as it is with its RTC (#B1: CONNECT
 *    FAX and ZyXEL, then the parameters and each page once the DTE
 *    sent a DC2).  At the end DISCONNECT0 (the document confirmed) or
 *    DISCONNECT1, and P<the remote's identity>.
 *
 */

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <deque>
#include <new>
#include <string>
#include <utility>

#include "dm_types.h"
#include "dsp.h"
#include "reinit.h"
#include "t30.h"
#include "t4.h"
#include <dsplibs.h>

using namespace dsp;

namespace {

const char DLE = 0x10, ETX = 0x03, SUB = 0x1a, DC2 = 0x12, XON = 0x11;

/* +FDR: the DTE's DC2 waited for so long at most */
const u32 TRIGGER_MS = 1000;
/* the call over and no command for so long: the engine ends it */
const u32 IDLE_END_MS = 10000;
/* class 6, sending: the DTE silent for so long ends the document (the
   page under way too), and before the first page, the call */
const u32 Z_END_MS = 2000;
const u32 Z_START_MS = 30000;
/* class 6 receiving with #B1: the call over, the DTE's DC2 waited for
   so long at most for the pages still held */
const u32 Z_DC2_MS = 60000;

/* what the DTE waits for the result of */
enum Cmd {
	CMD_NONE,
	CMD_CALL,               /* ATD, ATA */
	CMD_FDT,                /* the session first */
	CMD_FDT_DATA,           /* the page from the DTE */
	CMD_FET,
	CMD_FDR,
	CMD_FDR_TRIGGER,        /* CONNECT out: DC2 */
	CMD_FKS,
	CMD_Z_SEND,             /* class 6: the DTE's pages, to the end */
	CMD_Z_RECV,             /* class 6: the pages to the DTE */
};

/* text or a result for the DTE, in its turn */
struct Out {
	std::string text;
	int status;             /* FAX_STATUS_*, 0: the text */
};

/* receiving: a session (the CFR went out) or a page, as they came */
struct RxItem {
	bool session;
	unsigned params[8];
	char ident[21];
	char sub[21], pwd[21];          /* SUB and SID with the DCS */
	unsigned char nss[T30_NSF_MAX]; /* the NSS with it */
	s16 nss_len;
	T4Page page;
	s16 post;               /* the command after the page, -1 not yet */
};

struct Fax2 {
	struct modem *modem = nullptr;
	T30 *t30 = nullptr;
	struct fax2_settings set;
	bool caller = false;
	u32 srate = 8000;
	/* T.38: the core's sender of IFP packets (FAX2_t38_start()) */
	bool t38 = false;
	void (*t38_tx)(void *ctx, const void *ifp) = nullptr;
	void *t38_ctx = nullptr;
	bool ident_told = false;        /* receiving: +FTI said */
	std::deque<Out> out;
	size_t out_pos = 0;             /* of the first's text, written */
	Cmd cmd = CMD_CALL;
	u32 cmd_samples = 0;            /* since the state of cmd began */
	u32 idle_samples = 0;           /* the call over, no command */
	bool ending = false;            /* the call ends after the result */
	bool aborted = false;           /* +FKS */
	int hangup = -1;
	unsigned session[8] = {};
	bool session_set = false;

	/* sending */
	bool trained = false;           /* a CFR since the DIS */
	bool fcs_due = false;           /* +FCS not yet told for it */
	int fet = -1;                   /* +FET's for the page, -1: none */
	bool ppm = false;               /* class 2.0: the page ended with
					   <DLE><ppm>, no +FPS: after it */
	bool page_sent = false;         /* its MCF came */
	int page_post = 0;
	std::string data;               /* the page from the DTE */
	bool dle = false;
	/* the page's <DLE> format codes (T.32 Table 9): vr, ln, wd, df;
	   -1 none */
	int fmt[4] = { -1, -1, -1, -1 };
	int abort_code = 0;             /* +FHS for a page that +FFC refused */
	int vo = 0;                     /* a procedure interrupt agreed: 1
					   after PIP, 2 after PIN (+FVO) */
	int ps_set = -1;                /* +FPS for FAX2_info(), -1 none */
	T4Page ready;                   /* decoded, for next_page() */
	bool have_ready = false;
	/* +FFC lnc 2 and 3 (T.32 7.6): the rest of a page longer than the
	   session's, in partial pages after ready, each one after MPS;
	   the DTE sees one page */
	std::deque<T4Page> parts;

	/* receiving */
	std::deque<RxItem> rx;

	/* class 6: the remote's identity (20 characters), the session's
	   parameters for CONNECT FAX; sending, the page the DTE's data
	   builds, the pages whole, the time of its last data, pages T.30
	   took and sent; receiving, a DC2 come, the parameters not yet
	   sent (#B1) */
	std::string zid;
	std::string zparams;
	T4Rx zrx;
	T4Page zpage;
	bool zfine = false;
	std::deque<T4Page> zpages;
	u32 zlast = 0;
	unsigned zgiven = 0, zdone = 0;
	bool zdc2 = false;
	bool zparams_due = false;

	/* the name 2.0 has (c20), or class 2 (c2) */
	const char *name(const char *c20, const char *c2) const {
		return set.cls == 2 ? c2 : c20;
	}
	/* a line of text to the DTE */
	void text(const std::string &s) {
		out.push_back({ s + "\r\n", 0 });
	}
	/* characters to the DTE as they are */
	void raw(const std::string &s) {
		out.push_back({ s, 0 });
	}
	/* a result (FAX_STATUS_*) after what is due before it */
	void result(int st) {
		out.push_back({ std::string(), st });
	}
	/* the command's state c, its time from now */
	void start(Cmd c) {
		cmd = c;
		cmd_samples = 0;
	}
	std::string params(const unsigned *v) const;
	void info(const char *c20, const char *c2, const unsigned *v);
	void ident(const char *c20, const char *c2, const char *id);
	void addr(const char *c20, const char *s);
	void nsf(const char *c20, const unsigned char *d, s16 len);
	int hangup_code(const struct t30_status &st) const;
	int dte_decode(const struct t30_status &st);
	void hangup_line(const struct t30_status &st);
	void end_command(const struct t30_status &st);
	void dte_page();
	void deliver(RxItem &it);
	void step(const struct t30_status &st);
	void snapshot(unsigned *v, const struct t30_status &st) const;
	void zstep(const struct t30_status &st);
	void zcall(const struct t30_status &st);
	void zsend(const struct t30_status &st);
	void zrecv(const struct t30_status &st);
	void zsession(const char *id, s32 bps, bool fine);
	void zread();
	void zpage_end();
	void zend(const struct t30_status &st);
};

/* the page as octets for the DTE: MH with an RTC, the first bit of an
   octet its top one if msb, a <DLE> doubled if dle; with the packet
   protocol (pp, T.32 9.6) <SOH> as <DLE>A and <ETB> as <DLE>W */
std::string page_octets(const T4Page &page, bool msb, bool dle, bool pp = false)
{
	T4Bits b;
	std::string d;

	page.encode_mh(&b, 0, 0, 1);
	d.reserve((b.n + 7) / 8 + 16);
	for (size_t k = 0; k < (b.n + 7) / 8; k++) {
		u8 c = b.buf[k];
		if (!msb) {
			/* the first bit lowest */
			u8 r = 0;
			for (int j = 0; j < 8; j++)
				if (c & (1 << j))
					r |= static_cast<u8>(0x80 >> j);
			c = r;
		}
		if (dle && c == static_cast<u8>(DLE))
			d += DLE;
		if (pp && (c == 0x01 || c == 0x17)) {
			d += DLE;
			d += c == 0x01 ? 'A' : 'W';
			continue;
		}
		d += static_cast<char>(c);
	}
	b.release();
	return d;
}

/* the T.32 parameter codes of a rate: 0 2400 to 5 14400, then V.34's
   6 16800 to 13 33600 */
unsigned br_code(s32 bps)
{
	if (bps > 14400)
		return bps >= 33600 ? 13 :
			static_cast<unsigned>(5 + (bps - 14400) / 2400);
	return bps >= 14400 ? 5 : bps >= 12000 ? 4 : bps >= 9600 ? 3 :
		bps >= 7200 ? 2 : bps >= 4800 ? 1 : 0;
}

/* +FIS's br as bit/s on the fax modulations (V.34's rates: their
   14400) */
s32 br_bps(unsigned br)
{
	static const s32 bps[6] = { 2400, 4800, 7200, 9600, 12000, 14400 };
	return bps[br > 5 ? 5 : br];
}

/* vr,br,wd,ln,df,ec,bf,st */
std::string Fax2::params(const unsigned *v) const
{
	std::string s;
	for (int i = 0; i < 8; i++) {
		char b[16];
		snprintf(b, sizeof(b), "%s%u", i ? "," : "", v[i]);
		s += b;
	}
	return s;
}

/* +FIS:<v> or the like */
void Fax2::info(const char *c20, const char *c2, const unsigned *v)
{
	/* class 2.0: as +FNR says (+FCS: tpr, +FIS: and +FTC: rpr) */
	unsigned bit = strcmp(c20, "FCS") == 0 ? 2 : 1;
	if (set.cls == 20 && !(set.nr & bit))
		return;
	text(std::string("+") + name(c20, c2) + ":" + params(v));
}

/* +FCI:"<id>" or the like (none for no identity) */
void Fax2::ident(const char *c20, const char *c2, const char *id)
{
	/* class 2.0: as +FNR's idr says */
	if (set.cls == 20 && !(set.nr & 4))
		return;
	if (id && *id)
		text(std::string("+") + name(c20, c2) + ":\"" + id + "\"");
}

/* +FSA:"<SUB>", +FPA:"<SEP>" or +FPW:"<PWD>" (T.32 8.4.2.5; class 2.0
   only, none for none) */
void Fax2::addr(const char *c20, const char *s)
{
	if (set.cls == 20 && s && *s)
		text(std::string("+") + c20 + ":\"" + s + "\"");
}

/* +FNF:, +FNS: or +FNC: and the frame's FIF in hex, the octets apart
   (T.32 8.4.2.4; class 2.0, as +FNR's nsr says; none for none) */
void Fax2::nsf(const char *c20, const unsigned char *d, s16 len)
{
	static const char hex[] = "0123456789ABCDEF";
	if (set.cls != 20 || !(set.nr & 8) || len <= 0)
		return;
	std::string t = std::string("+") + c20 + ":";
	for (s16 k = 0; k < len; k++) {
		if (k)
			t += ' ';
		t += hex[d[k] >> 4];
		t += hex[d[k] & 15];
	}
	text(t);
}

/* T.32's wd (Table 21) of a width in pels: 0 A4 (also for none), 1 B4,
   2 A3 */
static unsigned width_wd(s16 w)
{
	return w == T4_WIDTH_A3 ? 2u : w == T4_WIDTH_B4 ? 1u : 0u;
}

/* the width in pels of T.32's wd (Table 9 and 21: 3 1216 and 4 864
   too) */
static s16 wd_width(unsigned wd)
{
	static const s16 w[5] = { T4_WIDTH, T4_WIDTH_B4, T4_WIDTH_A3, 1216,
				  864 };
	return wd < 5 ? w[wd] : T4_WIDTH;
}

/* the session as +FCS has it (MH, the rows' fill ours) */
void Fax2::snapshot(unsigned *v, const struct t30_status &st) const
{
	v[0] = st.fine ? 1 : 0;
	v[1] = br_code(st.bps);
	v[2] = width_wd(st.width);
	v[3] = static_cast<unsigned>(st.length);
	v[4] = 0;
	v[5] = st.ecm ? 2 : 0;
	v[6] = 0;
	v[7] = 0;
}

/* T.32's hangup status for how the call ended */
int Fax2::hangup_code(const struct t30_status &st) const
{
	bool tx = st.sending != 0;
	if (abort_code)
		return abort_code;
	if (st.interrupt == 3)
		return 103;     /* A3: our PIP or PIN, then DCN */
	if (aborted)
		return 2;
	switch (st.result) {
	case T30_OK:
		return 0;
	case T30_ERR_NO_FAX:
		return 11;
	case T30_ERR_INCOMPATIBLE:
		return tx ? 21 : 70;
	case T30_ERR_TRAINING:
		return tx ? 27 : 70;
	case T30_ERR_NO_RESPONSE:
		return tx ? (st.pages ? 52 : 25) : 73;
	case T30_ERR_PAGE:
		return tx ? 50 : 90;
	case T30_ERR_HANGUP:
		return tx ? 20 : 70;
	case T30_ERR_DOCUMENT:
		return 40;
	case T30_ERR_FILE:
		return 90;
	case T30_ERR_HOST:
	default:
		return tx ? 40 : 90;
	}
}

/* +FHS:<code> (2.0: the decimal digits as hexadecimal ones, 100 A0) or
   +FHNG:<code> */
void Fax2::hangup_line(const struct t30_status &st)
{
	char b[24];
	hangup = hangup_code(st);
	if (set.cls == 2)
		snprintf(b, sizeof(b), "+FHNG:%d", hangup);
	else
		snprintf(b, sizeof(b), "+FHS:%02X",
			 (hangup / 10) << 4 | hangup % 10);
	text(b);
}

/* the call is over with the command under way: its hangup status and
   result, then the end of the call */
void Fax2::end_command(const struct t30_status &st)
{
	hangup_line(st);
	result(cmd == CMD_CALL && st.result != T30_OK ? FAX_STATUS_NOCARRIER :
	       FAX_STATUS_OK);
	start(CMD_NONE);
	ending = true;
}

/* +FDT: the DTE's characters, the <DLE> codes taken out; at <DLE><ETX>
   the page decoded for next_page(), and OK.  Class 2.0 (T.32 8.3.3.7,
   Table 9): <DLE><ppm> ends the page with its post-page message, ','
   MPS, ';' EOM, '.' EOP, as +FET=0, 1 or 2 after <DLE><ETX>, without
   its +FPS: */
void Fax2::dte_page()
{
	char c;
	int post = -1;

	/* a character at a time: what follows <DLE><ETX> is commands */
	while (modem_recv_from_tty(modem, &c, 1) == 1) {
		if (!dle) {
			if (c == DLE)
				dle = true;
			else
				data += c;
			continue;
		}
		dle = false;
		if (c == DLE) {
			data += DLE;
		} else if (c == SUB) {
			data += DLE;
			data += DLE;
		} else if (c == '!' && set.cls == 20) {
			/* <DLE><pri> (8.3.3.8): PRI-Q after the page */
			t30_interrupt(t30);
		} else if (c >= 'a' && c <= 'n') {
			/* a format code: vr a b, ln c to e, wd f to j, df k
			   to n */
			int k = c - 'a';
			if (k < 2)
				fmt[0] = k;
			else if (k < 5)
				fmt[1] = k - 2;
			else if (k < 10)
				fmt[2] = k - 5;
			else
				fmt[3] = k - 10;
		} else if (c == ETX ||
			   (set.cls == 20 &&
			    (post = c == ',' ? 0 : c == ';' ? 1 :
			     c == '.' ? 2 : -1) >= 0)) {
			struct t30_status st;
			t30_get_status(t30, &st);
			int code = dte_decode(st);
			DSP_DBG("fax2: page from the DTE: %zu octets, "
				"%" PRId32 " rows\n", data.size(),
				ready.rows);
			data.clear();
			std::fill(std::begin(fmt), std::end(fmt), -1);
			start(CMD_NONE);
			if (code) {
				/* +FFC's checking: the session ends */
				ready.release();
				abort_code = code;
				t30_abort(t30);
				start(CMD_FKS);
				return;
			}
			if (ready.rows <= 0) {
				ready.release();
				result(FAX_STATUS_FRAME_ERROR);
				return;
			}
			have_ready = true;
			if (post >= 0) {
				/* (the OK, ERROR or +FHS once the remote
				   answered) */
				fet = post;
				ppm = true;
				start(CMD_FET);
				return;
			}
			result(FAX_STATUS_OK);
			/* what follows is commands */
			return;
		}
	}
}

/* the DTE's page (data) into ready at the session's width and
   resolution.  Its <DLE> format codes (fmt) as +FFC says (T.32
   8.5.3.6): 0 ignored, 1 checked (a mismatch gives the hangup status
   to end with: 41 resolution, 45 width, 47 coding), 2 or 3 converted
   (fine rows dropped or standard ones doubled, the width scaled or
   centred, MR and MMR decoded).  The length (ln: 0 A4, 1 B4, 2
   unlimited) against the session's: lnc 1 checks it (a longer one
   gives 46), lnc 2 and 3 divide a page longer than the session's
   (its rows) into partial pages (parts).  0, or the hangup status */
int Fax2::dte_decode(const struct t30_status &st)
{
	s16 sw = st.width ? st.width : T4_WIDTH, pw = sw;
	s16 fine = st.fine ? 1 : 0, pfine = fine, comp = 3;
	u32 opts = 0;
	if (fmt[0] >= 0 && fmt[0] != fine) {
		if (set.ffc[0] == 1)
			return 41;
		if (set.ffc[0] >= 2)
			pfine = static_cast<s16>(fmt[0]);
	}
	if (fmt[2] >= 0 && wd_width(static_cast<unsigned>(fmt[2])) != sw) {
		if (set.ffc[3] == 1)
			return 45;
		if (set.ffc[3] >= 2)
			pw = wd_width(static_cast<unsigned>(fmt[2]));
	}
	if (fmt[1] >= 0 && fmt[1] > st.length && set.ffc[2] == 1)
		return 46;
	if (fmt[3] > 0) {
		if (set.ffc[1] == 1)
			return 47;
		if (set.ffc[1] >= 2) {
			if (fmt[3] == 3)
				comp = 4;
			else
				opts = 1;
		}
	}
	T4Page p;
	p.init(pw, pfine);
	p.decode(reinterpret_cast<const unsigned char *>(data.data()),
		 data.size(), comp, opts, set.bo & 1, 0);
	ready.release();
	ready.init(sw, fine);
	if (pfine || !fine) {
		ready.fit(&p, pfine && !fine ? 2 : 1);
	} else {
		/* standard rows for a fine session: each one twice */
		T4Page q;
		q.init(sw, 0);
		q.fit(&p, 1);
		s16 stride = T4_STRIDE(sw);
		for (s32 y = 0; y < q.rows; y++) {
			ready.add_row(q.bits.data() +
				      static_cast<size_t>(y) * stride);
			ready.add_row(nullptr);
		}
	}
	parts.clear();
	if (set.ffc[2] >= 2 && st.length < 2) {
		/* T.4 2.2: 297 or 364 mm, 3.85 or 7.7 rows a mm */
		const s32 mm = st.length ? 364 : 297;
		const s32 most = fine ? mm * 77 / 10 : mm * 385 / 100;
		if (ready.rows > most) {
			const s16 stride = T4_STRIDE(sw);
			T4Page all = std::move(ready);
			for (s32 y0 = 0; y0 < all.rows; y0 += most) {
				T4Page q;
				q.init(sw, fine);
				for (s32 y = y0; y < all.rows && y < y0 + most; y++)
					q.add_row(all.bits.data() + static_cast<size_t>(y) * stride);
				parts.push_back(std::move(q));
			}
			ready = std::move(parts.front());
			parts.pop_front();
		}
	}
	return 0;
}

/* +FDR's page to the DTE: MH, the octets in +FBO's order, <DLE>
   shielded; +FPS, +FET, OK */
void Fax2::deliver(RxItem &it)
{
	std::string d = page_octets(it.page, set.bo & 1, true, set.pp != 0);
	char line[64];

	d += DLE;
	d += ETX;
	raw(d);
	snprintf(line, sizeof(line), "+%s:1,%" PRId32 ",0,0,0",
		 name("FPS", "FPTS"), it.page.rows);
	text(line);
	snprintf(line, sizeof(line), "+FET:%d", it.post < 0 ? 2 : it.post);
	text(line);
	result(FAX_STATUS_OK);
	DSP_DBG("fax2: page to the DTE: %" PRId32 " rows, %zu octets\n",
		it.page.rows, d.size());
}

/* the command under way, as far as the call lets it go */
void Fax2::step(const struct t30_status &st)
{
	if (set.cls == 6) {
		zstep(st);
		return;
	}
	switch (cmd) {
	case CMD_CALL:
		if (st.done) {
			end_command(st);
		} else if (st.sending && st.waiting == T30_WAIT_DCS) {
			/* the DIS, or (polled) the DTC */
			unsigned v[8] = { static_cast<unsigned>(st.remote_fine),
					  br_code(st.remote_bps),
					  width_wd(st.remote_width),
					  static_cast<unsigned>(st.remote_length), 0,
					  st.remote_ecm ? 2u : 0u, 0, 0 };
			text(std::string("+") + name("FCO", "FCON"));
			if (caller) {
				/* T.32 Table 13: NSF, CSI, DIS */
				nsf("FNF", st.remote_nsf, st.remote_nsf_len);
				ident("FCI", "FCSI", st.remote_ident);
				info("FIS", "FDIS", v);
				if (st.remote_poll)
					text(std::string("+") +
					     name("FPO", "FPOLL"));
			} else {
				/* T.32 Table 12: NSC, PWD, SEP, CIG,
				   DTC */
				nsf("FNC", st.remote_nsc, st.remote_nsc_len);
				addr("FPW", st.remote_pwd);
				addr("FPA", st.remote_sep);
				ident("FPI", "FCIG", st.remote_ident);
				info("FTC", "FDTC", v);
			}
			result(FAX_STATUS_OK);
			start(CMD_NONE);
		} else if (!caller && !rx.empty() && rx.front().session) {
			RxItem &it = rx.front();
			text(std::string("+") + name("FCO", "FCON"));
			/* T.32 Table 12: NSS, PWD, SUB, TSI, DCS */
			nsf("FNS", it.nss, it.nss_len);
			addr("FPW", it.pwd);
			addr("FSA", it.sub);
			ident("FTI", "FTSI", it.ident);
			info("FCS", "FDCS", it.params);
			ident_told = true;
			rx.pop_front();
			result(FAX_STATUS_OK);
			start(CMD_NONE);
		}
		break;
	case CMD_FDT:
		if (st.done) {
			end_command(st);
		} else if (st.waiting == T30_WAIT_DCS) {
			t30_session(t30, set.vr != 0, br_bps(set.br),
				    set.ec != 0, wd_width(set.wd > 2 ? 2 :
							  set.wd));
			t30_resume(t30);
		} else if (trained) {
			if (fcs_due) {
				snapshot(session, st);
				session_set = true;
				info("FCS", "FDCS", session);
				fcs_due = false;
			}
			result(FAX_STATUS_CONNECT);
			if (set.cls == 2)
				raw(std::string(1, XON));
			data.clear();
			dle = false;
			start(CMD_FDT_DATA);
		}
		break;
	case CMD_FDT_DATA:
		dte_page();
		break;
	case CMD_FET:
		if (vo && st.waiting == T30_WAIT_RESUME) {
			/* the procedure interrupt (8.3.3.7): +FVO, and OK
			   after PIP, ERROR after PIN */
			text("+FVO");
			result(vo == 1 ? FAX_STATUS_OK : FAX_STATUS_FRAME_ERROR);
			ppm = false;
			start(CMD_NONE);
			break;
		}
		if (page_sent) {
			char line[48];
			snprintf(line, sizeof(line), "+%s:1,0,0,0,0",
				 name("FPS", "FPTS"));
			if (!ppm)
				text(line);
			ppm = false;
			page_sent = false;
			if (page_post == 2) {
				/* the DCN, then +FHS */
				start(CMD_FKS);
				break;
			}
			result(FAX_STATUS_OK);
			start(CMD_NONE);
		} else if (st.done) {
			end_command(st);
		} else if (st.waiting == T30_WAIT_POST) {
			t30_resume(t30);
		}
		break;
	case CMD_FDR:
		if (vo && st.waiting == T30_WAIT_RESUME) {
			/* our PIP or PIN went (8.3.4.8): +FVO */
			text("+FVO");
			result(FAX_STATUS_OK);
			start(CMD_NONE);
			break;
		}
		if (st.sending && st.waiting == T30_WAIT_DCS) {
			/* polling: the DTC, then we receive */
			if (t30_poll(t30) < 0) {
				result(FAX_STATUS_FRAME_ERROR);
				start(CMD_NONE);
			}
			break;
		}
		while (!rx.empty() && rx.front().session) {
			/* (a poller hears the sender's TSI here first) */
			if (!ident_told) {
				nsf("FNS", rx.front().nss,
				    rx.front().nss_len);
				ident("FTI", "FTSI", rx.front().ident);
				ident_told = true;
			}
			info("FCS", "FDCS", rx.front().params);
			rx.pop_front();
		}
		if (!rx.empty() && (rx.front().post >= 0 || st.done)) {
			result(FAX_STATUS_CONNECT);
			start(CMD_FDR_TRIGGER);
		} else if (rx.empty() && st.done) {
			end_command(st);
		}
		break;
	case CMD_FDR_TRIGGER: {
		char b[64];
		int n;
		bool go = cmd_samples >= TRIGGER_MS * srate / 1000;
		while ((n = modem_recv_from_tty(modem, b, sizeof(b))) > 0)
			for (int i = 0; i < n; i++)
				if (b[i] == DC2)
					go = true;
		if (go) {
			deliver(rx.front());
			rx.pop_front();
			start(CMD_NONE);
		}
		break;
	}
	case CMD_FKS:
		if (st.done)
			end_command(st);
		break;
	case CMD_Z_SEND:
	case CMD_Z_RECV:
	case CMD_NONE:
		break;
	}
}

/* class 6: the remote's identity and the session's parameters for
   CONNECT FAX: the first 4 digits of the rate; V, the resolution; the
   DTE's data in MH (T0), 1728 pels (R0), any length (L2), no fill (C7) */
void Fax2::zsession(const char *id, s32 bps, bool fine)
{
	char b[48];
	zid = id ? id : "";
	zid.resize(20, ' ');
	snprintf(b, sizeof(b), "%" PRId32, bps);
	zparams = std::string("/S") + std::string(b).substr(0, 4) + "V" +
		(fine ? "1" : "0") + "T0R0L2C7P" + zid;
}

/* class 6: the end of the call, DISCONNECT0 (the document went
   through) or DISCONNECT1, with the remote's identity */
void Fax2::zend(const struct t30_status &st)
{
	bool ok = st.complete || st.result == T30_OK;
	hangup = hangup_code(st);
	if (zid.empty())
		zid.assign(20, ' ');
	text(std::string("DISCONNECT") + (ok ? "0" : "1") + "P" + zid);
	start(CMD_NONE);
	ending = true;
}

/* class 6, ATD or ATA: the DCS at once (#B2, calling: the DTC, and we
   receive); CONNECT FAX/... once the CFR came (sending) or went out
   (receiving; #B1: CONNECT FAX and ZyXEL); NO CARRIER if the call ends
   before (a remote with no document to be polled among them) */
void Fax2::zcall(const struct t30_status &st)
{
	if (st.done) {
		hangup = hangup_code(st);
		result(FAX_STATUS_NOCARRIER);
		start(CMD_NONE);
		ending = true;
	} else if (st.sending && st.waiting == T30_WAIT_DCS) {
		if (!caller) {
			/* a poller: there is nothing to send */
			t30_abort(t30);
			return;
		}
		if (set.zpoll) {
			if (t30_poll(t30) < 0)
				t30_abort(t30);
			return;
		}
		t30_session(t30, set.vr != 0, 14400, 0);
		t30_resume(t30);
	} else if (caller && trained) {
		zsession(st.remote_ident, st.bps, st.fine != 0);
		text("CONNECT FAX" + zparams);
		result(FAX_STATUS_CONNECT);
		zfine = st.fine != 0;
		zpage = T4Page();
		zpage.init(T4_WIDTH, zfine);
		zrx.init(&zpage, 0);
		zlast = 0;
		start(CMD_Z_SEND);
	} else if ((!caller || set.zpoll) && !rx.empty() &&
		   rx.front().session) {
		RxItem &it = rx.front();
		zsession(it.ident, br_bps(it.params[1]), it.params[0] != 0);
		rx.pop_front();
		if (set.zb) {
			text("CONNECT FAX");
			text("ZyXEL");
			zparams_due = true;
		} else {
			text("CONNECT FAX" + zparams);
		}
		result(FAX_STATUS_CONNECT);
		zdc2 = false;
		start(CMD_Z_RECV);
	}
}

/* class 6: the page the DTE's data built is whole (its RTC, or the
   data ended): to the pages to send, if it has rows; a new page */
void Fax2::zpage_end()
{
	zrx.release();
	if (zpage.rows > 0)
		zpages.push_back(std::move(zpage));
	zpage = T4Page();
	zpage.init(T4_WIDTH, zfine);
	zrx.init(&zpage, 0);
}

/* class 6: the DTE's data, bit by bit (the first bit of an octet its
   lowest) into the page it builds */
void Fax2::zread()
{
	char b[256];
	int n;

	while ((n = modem_recv_from_tty(modem, b, sizeof(b))) > 0) {
		zlast = cmd_samples;
		for (int i = 0; i < n; i++)
			for (int k = 0; k < 8; k++)
				if (zrx.bit((static_cast<u8>(b[i]) >> k) & 1))
					zpage_end();
	}
}

/* class 6 sending: the DTE's pages to T.30 one at a time; after each,
   MPS if the DTE's data goes on, EOP once it was silent for Z_END_MS;
   DISCONNECTn at the end */
void Fax2::zsend(const struct t30_status &st)
{
	bool quiet;

	if (st.done) {
		zend(st);
		return;
	}
	zread();
	quiet = cmd_samples - zlast >= Z_END_MS * srate / 1000;
	/* the data stopped in a page (no RTC): the page ends there */
	if (quiet && zrx.started) {
		zrx.end();
		zpage_end();
	}
	if (!have_ready && !zpages.empty()) {
		ready = std::move(zpages.front());
		zpages.pop_front();
		have_ready = true;
	}
	if (page_sent) {
		page_sent = false;
		zdone++;
	}
	/* the command after the page T.30 has (not yet confirmed) */
	if (fet < 0 && zgiven > zdone) {
		if (have_ready || !zpages.empty() || zrx.started)
			fet = 0;
		else if (quiet)
			fet = 2;
	}
	if (fet >= 0 && st.waiting == T30_WAIT_POST)
		t30_resume(t30);
	/* nothing from the DTE at all */
	if (!zgiven && !have_ready && !zrx.started &&
	    cmd_samples - zlast >= Z_START_MS * srate / 1000) {
		aborted = true;
		t30_abort(t30);
	}
}

/* class 6 receiving: each page to the DTE as it is, once T.30 has the
   command after it (#B1: once the DTE sent a DC2, the parameters
   first); DISCONNECTn once they all went */
void Fax2::zrecv(const struct t30_status &st)
{
	char b[64];
	int n;

	while ((n = modem_recv_from_tty(modem, b, sizeof(b))) > 0)
		for (int i = 0; i < n; i++)
			if (b[i] == DC2)
				zdc2 = true;
	/* (a session again, after an EOM) */
	while (!rx.empty() && rx.front().session)
		rx.pop_front();
	if (set.zb && zparams_due && zdc2) {
		/* (ZyXEL's buffer has 35 characters of it) */
		raw("\r\n" + zparams.substr(0, 35) + "\r\n");
		zparams_due = false;
	}
	while (!rx.empty() && (rx.front().post >= 0 || st.done) &&
	       (!set.zb || (zdc2 && !zparams_due))) {
		raw(page_octets(rx.front().page, false, false));
		rx.pop_front();
		zdc2 = false;
		cmd_samples = 0;
	}
	if (!rx.empty() && st.done &&
	    cmd_samples >= Z_DC2_MS * srate / 1000)
		rx.clear();
	if (rx.empty() && st.done)
		zend(st);
}

/* class 6: the call as far as it goes */
void Fax2::zstep(const struct t30_status &st)
{
	switch (cmd) {
	case CMD_CALL:
		zcall(st);
		break;
	case CMD_Z_SEND:
		zsend(st);
		break;
	case CMD_Z_RECV:
		zrecv(st);
		break;
	default:
		break;
	}
}

/* T.30's next page: the one the DTE gave, or not yet (2) */
s16 next_page(void *ctx, T4Page *page)
{
	Fax2 *f = static_cast<Fax2 *>(ctx);
	if (!f->have_ready)
		return 2;
	*page = std::move(f->ready);
	f->ready = T4Page();
	f->have_ready = false;
	f->zgiven++;
	return 1;
}

/* T.30's command after the page: MPS after a partial page that more
   follow (parts), else +FET's, or not yet */
s16 post_page(void *ctx)
{
	Fax2 *f = static_cast<Fax2 *>(ctx);
	return static_cast<s16>(!f->parts.empty() ? 0 : f->fet);
}

/* T.30 receiving: a page came */
void page_received(void *ctx, T4Page *page)
{
	Fax2 *f = static_cast<Fax2 *>(ctx);
	f->rx.emplace_back();
	RxItem &it = f->rx.back();
	it.session = false;
	it.page = *page;
	it.post = -1;
}

/* T.30's events */
void event(void *ctx, s16 ev, s16 arg)
{
	Fax2 *f = static_cast<Fax2 *>(ctx);
	struct t30_status st;

	t30_get_status(f->t30, &st);
	switch (ev) {
	case T30_EV_DIS:
		f->trained = false;
		break;
	case T30_EV_TRAINED:
		if (st.sending) {
			f->trained = true;
			f->fcs_due = true;
			break;
		}
		f->rx.emplace_back();
		{
			RxItem &it = f->rx.back();
			it.session = true;
			f->snapshot(it.params, st);
			std::memcpy(it.ident, st.remote_ident, sizeof(it.ident));
			std::memcpy(it.sub, st.remote_sub, sizeof(it.sub));
			std::memcpy(it.pwd, st.remote_pwd, sizeof(it.pwd));
			std::memcpy(it.nss, st.remote_nss, sizeof(it.nss));
			it.nss_len = st.remote_nss_len;
			it.post = -1;
			std::memcpy(f->session, it.params, sizeof(f->session));
			f->session_set = true;
		}
		break;
	case T30_EV_POST:
		/* a PRI-Q (with +FIE): +FPS says PIP (8.4.4.1); the DTE's
		   +FDR sends it, or what it set */
		f->ps_set = arg >= 3 ? 5 : 1;
		/* the page that came last */
		for (auto it = f->rx.rbegin(); it != f->rx.rend(); ++it)
			if (!it->session) {
				if (it->post < 0)
					it->post = arg;
				break;
			}
		break;
	case T30_EV_INTERRUPT:
		f->vo = arg;
		break;
	case T30_EV_PAGE_SENT:
		if (!f->parts.empty() && arg == 0) {
			/* a partial page: the next one, the DTE told
			   nothing */
			f->ready = std::move(f->parts.front());
			f->parts.pop_front();
			f->have_ready = true;
			break;
		}
		f->page_sent = true;
		f->page_post = arg;
		f->fet = -1;
		if (arg == 1)
			f->trained = false;     /* EOM: a DIS again */
		break;
	}
}


/* T.30's IFP packet to the core */
void t38_out(void *ctx, const struct t38_ifp *p)
{
	Fax2 *f = static_cast<Fax2 *>(ctx);
	if (f->t38 && f->t38_tx)
		f->t38_tx(f->t38_ctx, p);
}

} // namespace

/* (dsplibs.h) */
void *FAX2_create(struct modem *m, unsigned caller, unsigned srate,
		  const struct fax2_settings *s)
{
	Fax2 *f = new (std::nothrow) Fax2();
	struct t30_config c;

	if (!f)
		return nullptr;
	f->modem = m;
	f->set = *s;
	f->set.ident[sizeof(f->set.ident) - 1] = '\0';
	f->caller = caller != 0;
	f->srate = srate ? srate : 8000;
	zero(c);
	c.sending = f->caller;
	c.ident = f->set.ident;
	c.max_bps = br_bps(s->br);
	c.ecm = s->ec != 0;
	c.srate = static_cast<s32>(f->srate);
	c.next_page = next_page;
	c.page_received = page_received;
	c.ctx = f;
	c.host = 1;
	c.fine = s->vr != 0;
	c.post_page = post_page;
	c.event = event;
	c.polled = s->lp != 0;
	f->set.pi[sizeof(f->set.pi) - 1] = '\0';
	c.poll_ident = f->set.pi[0] ? f->set.pi : nullptr;
	/* +FSA, +FPA, +FPW and +FAP (T.32 8.5.1.12, 8.5.1.13) */
	f->set.sa[sizeof(f->set.sa) - 1] = '\0';
	f->set.pa[sizeof(f->set.pa) - 1] = '\0';
	f->set.pw[sizeof(f->set.pw) - 1] = '\0';
	c.sub = f->set.sa;
	c.sep = f->set.pa;
	c.pwd = f->set.pw;
	c.take_sub = static_cast<s16>(s->ap[0] != 0);
	c.take_sep = static_cast<s16>(s->ap[1] != 0);
	c.take_pwd = static_cast<s16>(s->ap[2] != 0);
	c.nsf = s->ns;
	c.nsf_len = static_cast<s16>(s->ns_len > T30_NSF_MAX ? T30_NSF_MAX :
				     s->ns_len);
	/* +FIS's wd: the widths offered (DIS bits 17 and 18) */
	c.wide = static_cast<s16>(s->wd >= 2 ? 1 : s->wd == 1 ? 2 : 0);
	/* ... its ln: the lengths (bits 19 and 20) */
	c.rec_length = static_cast<s16>(s->ln == 0 ? 1 : s->ln == 1 ? 2 : 0);
	c.interrupts = static_cast<s16>(s->ie != 0 && s->cls == 20);
	/* Class 2.0 with +FIE=1: the post-page response after the DTE's
	   +FDR (T3 at most), so that its +FPS can ask for an interrupt
	   for that page (8.3.4.8) */
	c.hold_post = static_cast<s16>(s->ie != 0 && s->cls == 20);
	/* +FIS's br above 5 (and ECM): V.34 half-duplex offered (T.30
	   Annex F); V.8 then says whether we send or poll (+FSP) */
	c.v34 = s->br > 5 && s->ec ? t30_v34() : nullptr;
	c.v34_poll = s->sp != 0;
	c.modem = m;
	c.t38_tx = t38_out;
	f->t30 = t30_create(&c);
	if (!f->t30) {
		delete f;
		return nullptr;
	}
	DSP_DBG("fax2: create, class %s, %s\n",
		s->cls == 2 ? "2" : s->cls == 6 ? "6" : "2.0",
		caller ? "caller" : "answerer");
	return f;
}

/* (dsplibs.h) */
void FAX2_delete(void *obj)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	if (!f)
		return;
	t30_free(f->t30);
	f->ready.release();
	f->zrx.release();
	f->zpage.release();
	for (T4Page &p : f->zpages)
		p.release();
	delete f;
}

/* (dsplibs.h) the T.30 machine on the samples, the command under way,
   what is due to the DTE: its text, and the next result */
int FAX2_process(void *obj, void *in, void *out, int count)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	struct t30_status st;

	if (f->t38) {
		/* the samples are T.38's time; the audio silent */
		t30_t38_time(f->t30, count);
		std::memset(out, 0, sizeof(s16) * static_cast<size_t>(count));
	} else {
		t30_process(f->t30, static_cast<const s16 *>(in),
			    static_cast<s16 *>(out), count);
	}
	f->cmd_samples += static_cast<u32>(count);
	t30_get_status(f->t30, &st);
	/* the host's part: the page it waits for is there */
	if (st.waiting == T30_WAIT_PAGE && f->have_ready) {
		t30_resume(f->t30);
		t30_get_status(f->t30, &st);
	}
	f->step(st);
	t30_get_status(f->t30, &st);
	if (st.done && f->cmd == CMD_NONE && f->out.empty()) {
		/* over, and nothing asked: the end of the call by itself in
		   a while (the DTE has its +FDR or ATH first) */
		f->idle_samples += static_cast<u32>(count);
		if (f->ending ||
		    f->idle_samples >= IDLE_END_MS * f->srate / 1000)
			return -1;
	} else {
		f->idle_samples = 0;
	}

	/* to the DTE, in turn: text as far as it takes it, a result */
	while (!f->out.empty()) {
		Out &o = f->out.front();
		if (o.status) {
			int s = o.status;
			f->out.pop_front();
			return s;
		}
		while (f->out_pos < o.text.size()) {
			int n = modem_send_to_tty(
				f->modem, o.text.data() + f->out_pos,
				static_cast<int>(o.text.size() - f->out_pos));
			if (n <= 0)
				return 0;
			f->out_pos += static_cast<size_t>(n);
		}
		f->out_pos = 0;
		f->out.pop_front();
	}
	return 0;
}

/* (dsplibs.h) */
int FAX2_command(void *obj, unsigned cmd, unsigned param,
		 const struct fax2_settings *s)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	struct t30_status st;

	/* (class 6 has none) */
	if (!f || f->cmd != CMD_NONE || f->set.cls == 6)
		return -1;
	t30_get_status(f->t30, &st);
	f->set.vr = s->vr;
	f->set.br = s->br;
	f->set.ec = s->ec;
	f->set.bo = s->bo;
	f->set.nr = s->nr;
	f->set.wd = s->wd;
	std::copy(s->ffc, s->ffc + 4, f->set.ffc);
	f->set.pp = s->pp;
	t30_set_nsf(f->t30, s->ns, static_cast<s16>(
			    s->ns_len > T30_NSF_MAX ? T30_NSF_MAX : s->ns_len));
	switch (cmd) {
	case FAX2_CMD_FDT:
		if (!st.sending || f->have_ready)
			return -1;
		f->start(CMD_FDT);
		break;
	case FAX2_CMD_RESUME:
		/* ATA or ATD after +FVO (T.32 8.3.1.2, 8.3.2.4): phase B
		   again */
		if (st.waiting != T30_WAIT_RESUME)
			return -1;
		f->vo = 0;
		f->caller = param == 0;
		f->trained = false;
		f->ident_told = false;
		t30_restart(f->t30, static_cast<s16>(param != 0));
		f->start(CMD_CALL);
		break;
	case FAX2_CMD_FDR:
		/* the response to the post-page command, which waits for
		   this +FDR (hold_post): PIP or PIN as +FPS says (8.3.4.8,
		   also to a PRI-Q), else MCF or RTN */
		if (s->ps >= 4 && s->ps <= 5 && f->set.cls == 20) {
			t30_interrupt(f->t30, static_cast<s16>(s->ps == 4));
			f->ps_set = 1;  /* (asked once) */
		}
		if (st.waiting == T30_WAIT_RESPONSE) {
			t30_resume(f->t30);
			t30_get_status(f->t30, &st);
		}
		/* (a caller polls, if the remote has a document) */
		if (st.sending && !(f->caller &&
				    st.waiting == T30_WAIT_DCS &&
				    st.remote_poll))
			return -1;
		f->start(CMD_FDR);
		break;
	case FAX2_CMD_FET:
		if (!st.sending || param > 2)
			return -1;
		f->fet = static_cast<int>(param);
		f->start(CMD_FET);
		break;
	case FAX2_CMD_FKS:
		if (!st.done) {
			f->aborted = true;
			t30_abort(f->t30);
		}
		f->start(CMD_FKS);
		break;
	default:
		return -1;
	}
	return 1;
}

/* (dsplibs.h) */
void FAX2_info(void *obj, struct fax2_info *i)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	std::memset(i, 0, sizeof(*i));
	i->hangup = -1;
	if (!f)
		return;
	std::memcpy(i->session, f->session, sizeof(i->session));
	i->session_set = f->session_set;
	i->hangup = f->hangup;
	i->ps = f->ps_set;
	f->ps_set = -1;
}

/* (dsplibs.h) the line becomes T.38: what goes out starts over on it */
int FAX2_t38_start(void *obj, void (*tx)(void *ctx, const void *ifp),
		   void *ctx, int max_data, int local_tcf)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	if (!f)
		return -1;
	f->t38_tx = tx;
	f->t38_ctx = ctx;
	f->t38 = true;
	t30_set_t38(f->t30, 1, max_data, local_tcf != 0);
	DSP_DBG("fax2: T.38 from now on%s\n", local_tcf ? ", local TCF" : "");
	return 0;
}

/* (dsplibs.h) back to the audio */
void FAX2_t38_stop(void *obj)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	if (!f || !f->t38)
		return;
	f->t38 = false;
	t30_set_t38(f->t30, 0, 0, 0);
	DSP_DBG("fax2: T.38 over\n");
}

/* (dsplibs.h) a packet that came */
void FAX2_t38_rx(void *obj, const void *ifp)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	if (f && f->t38)
		t30_t38_rx(f->t30, static_cast<const struct t38_ifp *>(ifp));
}

/* (dsplibs.h) a packet lost */
void FAX2_t38_lost(void *obj)
{
	Fax2 *f = static_cast<Fax2 *>(obj);
	if (f && f->t38)
		t30_t38_lost(f->t30);
}
