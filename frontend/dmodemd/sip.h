/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    sip.h - dmodemd's telephone line: a SIP user agent (on libre) in the
 *            same process, in place of the external d-modem program
 *
 *    The modem gets each call's audio through one end of a socketpair,
 *    16 bit linear at 8000 Hz in frames of 20 ms, paced by the SIP side
 *    (it reads a frame from the call, the modem answers with one).  A
 *    call ends with that socket: whichever side closes it.
 *
 *    A fax call may go over to T.38 (SIP_T38, on by default) while the
 *    modem is in fax mode (set_fax()): when the far end asks, or a
 *    second after we answered one; and when the far end asks while the
 *    modem answers adaptively (set_t38_offers(): +FAA=1).  Its audio stops then (the socket
 *    stays, for the call's end), and the modem's fax engine has the
 *    call's T.38 instead (t38(): UDPTL, RTP or TCP); a "T38" line on the control
 *    descriptor says so, an "AUDIO" line that the call is back on the
 *    audio.
 *
 */

#ifndef __SIP_H__
#define __SIP_H__

#include <string>

#include "dm_types.h"
#include "portable.h"

namespace sip {

/* the audio formats that the codec list (Config::codecs, $SIP_CODECS)
   can hold, one bit each; the bit of a call's law (1 PCMU .. 4 L16) is
   1 << (law - 1) */
enum Codec : u8 {
	CODEC_PCMU = 1,         /* G.711 mu-law (PCMU/8000) */
	CODEC_PCMA = 2,         /* G.711 A-law (PCMA/8000) */
	CODEC_CLEARMODE = 4,    /* RFC 4040's CLEARMODE/8000 */
	CODEC_L16 = 8,          /* RFC 3551's L16/8000 */
	CODEC_G711 = CODEC_PCMU | CODEC_PCMA,
	CODEC_ALL = CODEC_G711 | CODEC_CLEARMODE | CODEC_L16
};

struct Config {
	const char *user;       /* account (SIP_LOGIN=user:password@domain);
				   NULL or "" with no domain: anonymous,
				   no account (SIP_LOGIN=anonymous): no
				   registration, calls dialled to a URI
				   (ATDsip:alice@example.com) from
				   "Anonymous" <sip:anonymous@
				   anonymous.invalid>, and calls taken
				   that come straight to our address */
	const char *password;
	const char *domain;     /* host[:port] of the registrar / proxy */
	s32 port;               /* local UDP port (5060) */
	bool listen;            /* register, and take calls in */
	const char *record;     /* $DMODEM_REC: the audio both ways in
				   <record>.rx and <record>.tx */
	bool t38;               /* $SIP_T38 (not "no"): fax over T.38 */
	s16 t38_transport = 0;  /* $SIP_T38: the T.38 transport that we
				   ask for (a T38 value below): "tcp"
				   TCP with TPKT, "rtp" RTP, else
				   UDPTL.  We accept all three when the
				   far end asks */
	bool clearmode = true;  /* $SIP_CLEARMODE (not "no"): RFC 4040's
				   64 kbit/s clear channel, an ISDN data
				   call's, taken when an offer has it
				   first, and offered first for the
				   modem's AT+MS=CLEAR */
	s16 l16 = 1;            /* $SIP_L16: 16-bit linear samples
				   (L16/8000, RFC 3551), where V.ARC sends
				   the samples as the data: 0 ("no") never,
				   1 (unset) taken when an offer has it
				   first, 2 ("yes") also offered first */
	u8 codecs = CODEC_ALL;  /* $SIP_CODECS: the audio formats (Codec
				   bits) that we offer and accept, for
				   tests and fault isolation.  A format
				   not in it is not offered, and an
				   offer's format not in it is not
				   taken.  clearmode false and l16 0
				   also remove theirs.  Nothing left:
				   start() fails */
	s16 srtp = 1;           /* $SIP_SRTP: SRTP (RFC 3711, its keys in
				   SDP's a=crypto, RFC 4568): 0 ("no")
				   never, an RTP/SAVP line declined; 1
				   (the default) an RTP/SAVP offer
				   answered in SRTP, ours plain RTP; 2
				   ("require") ours RTP/SAVP, and plain
				   RTP declined */
	bool v152 = true;       /* $SIP_V152 (not "no"): V.152's voice
				   band data, our G.711 formats marked
				   a=gpmd:<pt> vbd=yes, and a VBD
				   format the far end has taken first */
	s16 red = 2;            /* $SIP_RED (0 to 3, 0 or "no" off):
				   RFC 2198's redundancy, V.152's assured
				   VBD mode for a lossy trunk: each of
				   our packets has this many frames
				   before it again, and a lost packet of
				   the far end's is had from those after
				   it; red/8000 offered, and taken when
				   an offer has it (rtp_red.h) */
	s16 jitter_ms = 60;     /* $SIP_JITTER (20 to 1000): the jitter
				   buffer's delay, fixed (V.152's
				   constant latency): longer for a
				   trunk whose packets come late */
	bool v150 = false;      /* $SIP_V150 ("yes"): V.150.1's modem
				   relay, a data call's octets over SPRT
				   when the far end (a gateway) has it:
				   offered with our audio, and taken
				   when an offer has it (v150.h) */
	bool nse = true;        /* $SIP_NSE (not "no"): Cisco's NSE
				   (X-NSE/8000, events 192-194) in our
				   offers, and taken when an offer has
				   it: a Cisco gateway's modem
				   passthrough is negotiated with the
				   call.  We send 192 and 193 at our
				   modem's answer tone, and send the
				   far end's 192 and 193 back
				   (rtp_nse.h) */
	bool tcp = true;        /* $SIP_TCP (not "no"): SIP over TCP too,
				   on the same port: a host whose NAPTR
				   or SRV records (RFC 3263) name TCP
				   (SIP+D2T, _sip._tcp) is reached over
				   it, and calls taken over it */
	const char *dns = nullptr;      /* $SIP_DNS: the DNS servers for
					   SRV and NAPTR, addresses (with
					   :port, 53 if none) apart by
					   commas or spaces; NULL: the
					   system's (/etc/resolv.conf; a
					   system without one, Android,
					   gives them here).  A host's
					   name, dialled or the account's
					   domain, with no port is found as
					   RFC 3263 has it: NAPTR, else
					   SRV (_sip._tcp, _sip._udp),
					   else A/AAAA at 5060; with a
					   port, A/AAAA alone */
	const char *accept_from = nullptr;
					/* the hosts that can send us
					   requests (an INVITE, OPTIONS),
					   in addition to the registrar:
					   addresses, networks (with
					   /prefix) and host names,
					   separated by commas or spaces;
					   "any" for all the hosts.  NULL:
					   $SIP_ACCEPT_FROM.  If it is
					   empty, a user agent that
					   registers takes requests only
					   from the addresses of the
					   registrar's responses; an
					   anonymous one from all the
					   hosts.  A T.38 TCP connection
					   goes only to the host of the
					   call's SIP peer, the registrar
					   or a host of this list */
	const char *listen_addr = nullptr;
					/* our addresses for SIP, as
					   accept_from has them (no host
					   names); NULL: $SIP_LISTEN_ADDR.
					   Empty: all our addresses */
	s16 log_level = -1;             /* 1 errors .. 4 the SIP messages,
					   0 none; -1: $SIP_LOG_LEVEL, or
					   4.  The lines go to the modem's
					   log hook if it has one
					   (dcore::log_set_hook()), else to
					   stderr */
};

/* the codec list of text ($SIP_CODECS: names separated by commas or
   spaces, case ignored: pcmu, ulaw, g711u, pcma, alaw, g711a, g711 (both
   laws), clearmode, l16, all) into *codecs (Codec bits); false if a name
   is not known (it goes into *bad if bad is not NULL) or the list is
   empty.  *codecs changes only on success */
bool parse_codecs(const char *text, u8 *codecs, std::string *bad = nullptr);

/* $SIP_LOGIN and friends into cfg; false (with a message) if unusable */
bool config_from_env(Config &cfg, bool listen);

/* start the user agent; returns the descriptor its RING and CANCEL lines
   come on (a call waits for ANSWER, or the caller gave up; ahead of the
   first RING, CALLER with the date, number and name: sip_modem.cpp's
   caller()), T38 and
   AUDIO (the call's fax went over to T.38, or back), and for a call we
   dial ANSWERED (it is up) or FAILED <SIP status> (it never came up; 0
   for no response), ahead of the end of its audio; or -1.  A call we
   dial has its audio from a provisional response with SDP on (183
   Session Progress's early media: the ringing tone, a busy tone, an
   announcement). */
int start(const Config &cfg);
/* the SIP thread ended (the call hung up, the registration given up) */
void stop();

/* hand a call its audio socket (taken over in any case): dial a number,
   or answer the call that rings.  If there is none, or the line is busy,
   the socket is closed at once (NO CARRIER). */
void dial(const char *number, int audio_fd);
/* the user part of the URI that dial string dial calls: a telephone
   number as V.250 has it (ATDT555-1000, ATD9,W5551000) its digits and
   DTMF characters only (5551000, 95551000); anything else is a name
   (ATDalice), taken as it is (sip_dial.cpp) */
std::string dial_user(const char *dial);
/* dial string dial is a SIP URI of its own, dialled as it is with no
   account's domain: sip:alice@example.com, sips:..., or user@host
   (ATDalice@bbs.example.com, ATD5551000@192.0.2.7), a host's name or
   address after the last @ (V.250's @ has digits after it) */
bool dial_is_uri(const char *dial);
/* the URI that dial string dial calls: its own (dial_is_uri()), else
   dial_user()'s user at the account's domain; "" when it has none (an
   anonymous user agent, no account: only a URI can be dialled) */
std::string dial_uri(const char *dial, const std::string &domain);
/* the host of SIP URI uri that DNS's NAPTR and SRV records find (RFC
   3263: a name with no port, no maddr; transport= leaves SRV alone, said
   in *srv_only), "" for one that needs none (an address, or a port)
   (sip_dial.cpp) */
std::string service_host(const std::string &uri, bool *srv_only = nullptr);
void answer(int audio_fd);

/* the caller of a call that rings, as caller ID gives it: a number and
   a name, each withheld or not (empty when not known) */
struct Caller {
	std::string number, name;
	bool number_withheld = false, name_withheld = false;
};
/* the caller from its address (P-Asserted-Identity's if there is one,
   else From's): uri its URI (sip:, sips: or tel:), dname its display
   name, privacy the Privacy header ("" if none: "id", "user" or
   "header" withhold both, as does an anonymous URI or display name)
   (sip_dial.cpp) */
Caller caller_of(const std::string &uri, const std::string &dname,
		 const std::string &privacy);

/* the format of the current call: 1 mu-law, 2 A-law, 3 CLEARMODE (its
   octets as A-law samples, which give every octet back), 0 not known
   yet */
s16 law();
/* the current call is a clear 64 kbit/s channel (its offer asked for
   CLEARMODE first, or it is in CLEARMODE): the modem runs its clear
   channel pump on it */
bool clear();
/* the modem's next calls are for a clear channel (AT+MS=CLEAR): our
   offers have CLEARMODE first, then PCMA and PCMU */
void set_clear(bool want);

/* the modem is in fax mode: its calls may go over to T.38 */
void set_fax(bool fax);
/* the modem answers adaptively (+FAA=1), the call not known to be data
   or fax yet: a T.38 offer of the far end's is taken (it makes the call
   a fax call), though we ask for none */
void set_t38_offers(bool take);

/* telephone-events (RFC 4733): the current call has them (its far end
   offered or took ours); a hook flash of ms on it, as event 16, sent
   in place of the audio while it lasts.  The far end's DTMF digits and
   RFC 4734's tones sent as events reach the modem as their tones, as on
   an analogue line (rtp_events.h). */
bool can_flash();
void flash(u32 ms);

/* V.150.1's modem relay: the current call has it (both ends' SDP), and
   the modem is not in fax mode: the modem runs its relay pump on it
   (DP_RELAY), and its data goes as octets over SPRT, the audio off
   while it does.  relay_state() starts the session (the caller's
   SSE:M, the answerer's answer tone) and gives its state as struct
   dp_relay's: 0 not up yet, 1 up (its rates each way into *tx, *rx),
   -1 over or none; relay_read() the far end's octets (up to max: how
   many), relay_write() ours (how many it took) */
bool relay();
s16 relay_state(s32 *tx, s32 *rx);
s32 relay_read(u8 *buf, s32 max);
s32 relay_write(const u8 *buf, s32 n);

/* the current call's T.38, as the far end has it */
struct T38 {
	enum Transport { UDPTL, RTP, TCP };
	s16 transport;                  /* UDPTL, RTP or TCP (TPKT) */
	int fd;                         /* UDPTL and RTP: our UDP socket.
					   TCP: our listening socket
					   (listening), else a socket that
					   connects to peer (started, not
					   waited for).  The caller's own
					   descriptor of it */
	bool listening;                 /* TCP: the far end connects to
					   fd: accept() its connection */
	struct sockaddr_storage peer;   /* the far end's address */
	socklen_t peer_len;
	s16 rtp_tx_pt;                  /* RTP: the payload type that we
					   send (the far end's t38/8000) */
	s16 rtp_rx_pt;                  /* RTP: the payload type that we
					   receive (our t38/8000) */
	s32 version;                    /* T38FaxVersion agreed */
	s32 max_datagram;               /* its T38FaxMaxDatagram, 0 if
					   none */
	bool redundancy;                /* UDPTL: T38FaxUdpEC
					   t38UDPRedundancy */
	bool fec;                       /* UDPTL: T38FaxUdpEC t38UDPFEC */
	bool local_tcf;                 /* T38FaxRateManagement localTCF
					   (method 1: no TCF over T.38),
					   else transferredTCF */
};
/* the current call's T.38 into t, while it is on; false if it is not */
bool t38(T38 *t);
/* Return true if the host of a can make the T.38 TCP connection of the
   current call: the host of the call's SIP peer, of the T.38 line of
   its SDP, of the registrar, or a host of accept_from (Config). */
bool t38_host_ok(const struct sockaddr *a);

} // namespace sip

#endif /* __SIP_H__ */
