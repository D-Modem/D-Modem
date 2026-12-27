# What the modem does

The D-Modem DSP code is in `dsp/`. At first, its interface was compatible with the binary-only DSP library of Smart Link (`dsp/dsplibs.h`). Thus, it keeps most of the structure of that interface. The code is in C++. It is portable to most architectures with few changes.

## Modulations and protocols

The modem has these functions:

- V.8 and V.34 (up to 33600 bps), and V.FC, the protocol of Rockwell before V.34 ([docs/dsp/vfc.md](dsp/vfc.md)).
- V.8 bis before V.8 (`AT+A8E=1,1,,1`, [docs/dsp/v8bis.md](dsp/v8bis.md)). With V.8 bis, the modem also has V.70 voice and data together (`+DSVD=1`, [docs/specs/v70.md](specs/v70.md)). V.70 gives a data channel and a G.729 Annex A voice channel, with the silence compression of Annex B, through the multiplexer of V.76. The voice goes to the handset of a SmartUSB56 or to a `--dsvd-audio` command.
- V.32bis (14400 bps) and V.32, and V.32terbo (19200 bps, [docs/dsp/v32terbo.md](dsp/v32terbo.md)).
- HST of USRobotics (16800 bps in one direction, [docs/dsp/hst.md](dsp/hst.md)) and PEP of Telebit (about 20000 bps, [docs/dsp/pep.md](dsp/pep.md)).
- V.61, speech and data at the same time on one analogue carrier ([docs/dsp/v61.md](dsp/v61.md)).
- V.cvm, the proposal of D-Modem for data through mobile telephone calls ([docs/dsp/vcvm.md](dsp/vcvm.md)).
- The ZyX modes of ZyXEL (7200 to 19200 bps at 2742.857 baud, `AT+MS=ZYX`, [docs/dsp/zyxel.md](dsp/zyxel.md)). They connect D-Modem to D-Modem. A part of the signal is a best guess, thus a real ZyXEL modem probably does not connect yet.
- V.26 ter (2400 bps duplex, `AT+MS=V26T`) and V.26 bis (2400 bps in one direction with the 75 bps backward channel, `AT+MS=V26B`, [docs/dsp/v26.md](dsp/v26.md)).
- V.22bis, V.22 and Bell 212A, with the fast connect of point of sale terminals (`ATS49=1`).
- V.29 FastPOS (`AT+MS=V29FP`, [docs/dsp/fastpos.md](dsp/fastpos.md)). This is half duplex 9600 bit/s for card terminals.
- V.23, V.21 and Bell 103.
- V.18 text telephones. These are the 5-bit TTY mode, DTMF, EDT, Bell 103, the V.23 of Minitel, the V.21 text telephones, and the mode of V.18 between two V.18 modems. V.18 also has automoding, and 5-bit telex and RTTY with their own rates and tones.
- Contact ID alarm reports (SIA DC-05). `AT+MS=CONTACTID` answers as the receiver of a central station and sends each event as a line to the DTE. Or, it calls as an alarm panel.
- Fixed-line SMS (ETSI ES 201 912). `AT+MS=SMS` answers and sends each text message to the DTE. Or, it calls and sends the messages of the DTE.
- Class 1, 2 and 2.0 fax (V.17, V.29, V.27ter and V.21 HDLC). The built-in fax machine sends and receives these, with error correction:
  - T.85 JBIG pages.
  - T.42 JPEG colour and grey-scale pages.
  - T.43 lossless colour pages.
  - T.44 mixed raster content pages.
  - T.434 binary files.
- The speaker of the modem (`ATM`, `ATL`): the audio of the call on a sound device of the computer, with `dmodemd --speaker` on Linux (ALSA), Windows (waveOut) and Haiku ([docs/speaker.md](speaker.md)).
- Call progress, caller ID and voice. The voice formats include ZyXEL's ADPCM of 2, 3 and 4 bits at 9600 samples a second (`AT+VSM=134` to `136`, [docs/dsp/zyxel-adpcm.md](dsp/zyxel-adpcm.md)).
- ZyXEL's secondary channel as the Elite 2864 makes it: V.34's 200 bit/s auxiliary channel, asked for with `AT*S1` (the connect rate is 200 bit/s more; D-Modem sends ones on it).
- ZyXEL's type 2 security: a password from the caller before the data passes, and a call back (`AT*G3` to `AT*G5`, [docs/proprietary/zyxel-security.md](proprietary/zyxel-security.md)).
- ZyXEL's encryption of the Elite 2864I on ISDN: DES or triple DES in 64-bit CFB on X.75 and V.120, with a 128-bit Diffie-Hellman key exchange or a key from `ATCK` (`ATS102`, [docs/proprietary/zyxel-des.md](proprietary/zyxel-des.md)).
- ZyXEL's own fax mode for old ZyXEL fax programs (`AT+FCLASS=6`, `#B0` to `#B3` with polling and the ring cadence meter, `CONNECT FAX/...`, `DISCONNECTn`, [docs/proprietary/zyxel-fax.md](proprietary/zyxel-fax.md)).

## PCM modes

D-Modem can be the two ends of a 56k call ([docs/dsp/README.md](dsp/README.md#the-two-ends-of-a-56k-call)):

- The digital modem, on an 8000 Hz G.711 line (SIP or a PBX module). It
  has V.90, and the quick connect, modem-on-hold and PCM upstream of
  V.92, with rate renegotiation ([docs/dsp/v90.md](dsp/v90.md),
  [docs/dsp/v92.md](dsp/v92.md)). PCM upstream gave up to 41333 bps in
  the tests with real modems.
- The analogue modem, on modem hardware (`-a`, `--usb`). It has V.90 and V.92 (up to 56000 bps down and 48000 bps up, [docs/dsp/v90a.md](dsp/v90a.md)).
- The analogue modem on a SIP line, without hardware, when it calls a 56k server: V.90, V.92, K56flex and x2 ([docs/dsp/sip-client.md](dsp/sip-client.md)).

It also has these PCM modes:

- V.91 between two digital modems (up to 62667 bps in the two directions, [docs/dsp/v91.md](dsp/v91.md)).
- K56flex, at the two ends ([docs/dsp/k56flex.md](dsp/k56flex.md)).
- x2 of USRobotics, as the server and as the client ([docs/dsp/x2.md](dsp/x2.md)). The [x2 upgrade host](proprietary/x2-upgrade.md) enables x2 in a Courier that calls in.

## Copper pairs, leased lines and digital channels

On a bare copper pair (not a telephone line), the modem has its own wideband mode V.wb (`AT+MS=VWB`, [docs/dsp/vwb.md](dsp/vwb.md)). V.wb is DMT at 96 kHz for the WB stick of pico-serial, which `dmodemd --usb` operates. It sends up to about 149000 bps in each direction.

On a leased line or a dry pair in the voice band, use `AT&L1` for 2-wire and `AT&L2` for 4-wire ([docs/leased.md](leased.md)). In these modes:

- All modulations operate with no dial tone or ring signal.
- V.29, V.33, V.27ter, V.26 and Bell 201, 202 and 208 operate as 4-wire leased-line modems on a continuous carrier.
- V.91 operates symmetric PCM (up to 62667 bps in the two directions) on a 4-wire digital circuit with no V.8 (`AT&L2+MS=V91`).
- The modem has the loop tests of V.54, with the self-test of V.52 (`AT&T`) and the simulated carrier of V.13 (S48).

On a clear 64 kbit/s digital channel (the data call of an ISDN B-channel), `AT+MS=CLEAR` operates at 64000 bps in the two directions with no modulation ([docs/isdn.md](isdn.md)). dmodemd receives these calls through SIP in CLEARMODE (RFC 4040). The Asterisk module receives ISDN data calls (a digital bearer, from chan_dahdi) in the same way.

For more data, refer to [docs/dsp/](dsp/README.md). For the tests, refer to [docs/testing.md](testing.md).

## The data link layer and the modem core

`link/` is the data link layer between the data pumps and the DTE ([docs/link.md](link.md)). It has these functions:

- V.42 error correction (LAPM, with its detection phase).
- MNP 2 to 4 (the alternative procedure of V.42) and MNP 10 for modems without LAPM ([docs/proprietary/mnp/README.md](proprietary/mnp/README.md)).
- V.44, V.42bis and MNP 5 compression (and zstd between two D-Modems).
- The ETC cellular mode of the 3Com Megahertz PC Cards (`AT&F5`, `AT&F6`, S116 and the transmit filter of `AT+EF`; [docs/link-details.md](link-details.md)).
- Plain asynchronous characters. Or, as an alternative, the synchronous access mode of V.80 for DTEs that make their own frames of data, for example H.324 terminals.

`core/` is the modem core in C++ ([docs/core.md](core.md)). It contains the AT commands, the S-registers, the result codes, the state machine of the call and its timers. It has the same behaviour as the slmodemd core of Smart Link. dmodemd, libdmodem and modem_test use it.
