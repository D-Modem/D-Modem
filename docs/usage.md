# Using dmodemd

dmodemd is the modem. It started as the slmodemd of Smart Link (the sl-modem-daemon package of Debian). Now it is a C++ program on the modem core (`core/`), with the open DSP and a SIP user agent (on libre) built in. Its AT commands are the commands of D-Modem, a superset of the commands of the original. The audio of each call comes from SIP, and the modem shows as a pty. With `-a`, the line is the codec of a softmodem through ALSA instead, as [Softmodem hardware](#softmodem-hardware) tells.

Configure the SIP account in the SIP_LOGIN environment variable (`SIP_PORT` sets the local SIP port, 5060 by default):

    # export SIP_LOGIN=username:password@sip.example.com

If you have no account, `SIP_LOGIN=anonymous` runs an anonymous user agent. In this mode:

- The user agent does not register.
- Calls go out from `"Anonymous" <sip:anonymous@anonymous.invalid>` (RFC 3323) to a SIP URI, which the user agent dials as it is (refer to [Dialing](#dialing)).
- With `-L`, the user agent answers the calls that come directly to the address of the machine and `SIP_PORT`. It answers calls from all hosts. To answer calls only from some hosts, set `SIP_ACCEPT_FROM` (refer to [Hosts that can call](#hosts-that-can-call)).

If a far end asks for credentials (401, 407), it gets none, and the call stops.

The user agent finds a host name (the domain of the account, or a dialed `sip:user@host`) as RFC 3263 tells. If the name has no port, it uses these records in this sequence:

1. The NAPTR records (`SIP+D2U` for UDP, `SIP+D2T` for TCP).
2. If there are no NAPTR records, the SRV records (`_sip._tcp`, then `_sip._udp`).
3. If there are no SRV records, the address (A/AAAA) at port 5060.

If the name has a port (`sip.example.com:5070`), the user agent uses only its address. SIP runs on UDP and also on TCP on the same port. Thus, if the records of a provider give TCP, the user agent uses TCP (`SIP_TCP=no` keeps SIP on UDP). The user agent uses the DNS servers of the system. To use different servers, set `SIP_DNS=<address>[:port],...`. `SIP_LOG_LEVEL=3` logs each lookup. `SIP_LOG_LEVEL=4` also logs the destination of each message.

`SIP_LOG_LEVEL` sets the quantity of log data from the SIP user agent (a number, 4 by
default; a higher number gives more data). `DMODEM_REC=<base>` records the line audio of each call
as it goes through the modem. The received audio goes in `<base>.rx`, and the
sent audio goes in `<base>.tx`. `DMODEM_NVRAM=<file>` sets the file of the
stored profile (AT&W). `DMODEM_NVRAM=none` gives no NVRAM. The `--nvram` option
wins over the variable. The [environment variables](reference/environment.md)
page gives all the variables, and [dmodemd's command line](reference/dmodemd.md) gives
all the options.

Next, run dmodemd. For debug logging, use -d<level>.

    # ./build/dmodemd/dmodemd -d9
    D-Modem: version 1.0.0 Oct 15 2026 07:44:51
    symbolic link `/dev/ttyDM0' -> `/dev/pts/3' created. 
    modem `dmodem0' created. TTY is `/dev/pts/3' 
    Use `/dev/ttyDM0' as modem device, Ctrl+C for termination.

In a different terminal, connect to the new serial device at 115200 bps:

    # screen /dev/ttyDM0 115200

Now you can use this terminal (almost) as you use a normal modem, with standard AT commands. [docs/at_commands.pdf](at_commands.pdf) gives all of them.

Our SIP connection has no dial tone. Thus, you must disable dial tone detection:

    atx3 
    OK

By default (`AT+MS=92`), the modem negotiates the best common modulation
with V.8. This is V.91 with another digital modem that calls with
`AT+MS=V91`, or V.90 or V.92 with an analogue 56k modem. It is also V.90
or V.92 as the client of a 56k server
([docs/dsp/sip-client.md](dsp/sip-client.md)), or V.34 at up to 33600
bps. If necessary, it is V.32bis or lower. dmodemd keeps the audio of
the call free of sample slips, because V.34 must have this. It uses a
fixed jitter buffer, and runs the modem at the 8000 Hz of the call. Over
a clean G.711 path (the tests in `frontend/asterisk/test`), V.34
connects at 33600 bps. A real PSTN gateway adds its own impairments.
Thus, it can be necessary to select a modulation and data rate manually.
For example, the subsequent command selects V.32bis with a data rate of
4800 – 9600 bps. For more details, refer to the manual.

    at+ms=132,0,4800,9600 
    OK

## The speaker

`--speaker=<device>` sends the audio of the call to a sound device, as
the speaker of a hardware modem does. `ATM` and `ATL` control it. For
example, `dmodemd --speaker=default`. Refer to
[The speaker of the modem](speaker.md).

## Fax
dmodemd is a class 1 fax modem (`AT+FCLASS=1`). It is also a class 2 and 2.0
fax modem (`AT+FCLASS=2`, `AT+FCLASS=2.0`, T.32). In class 2 and 2.0, the modem runs T.30, and the
software sends, receives and polls the pages. Fax software can use these classes on the pty of dmodemd, for example
efax:

- `efax -d /dev/ttyDM0 -o1 -iX3 -t <number> page.tif` sends a page.
- `-iS0=1 -w -r <prefix>` waits for a call and receives.

efax reads a TIFF page up to its RTC, as efix writes them. A fax call changes
to T.38 when the other end asks for it, or one second after dmodemd
answered the call. The software uses the same commands and gets the same results, but the call uses its
UDPTL instead of its audio. `SIP_T38=no` keeps faxes on the audio.
dmodemd also accepts T.38 over TCP and over RTP when the other end asks
for it. `SIP_T38=tcp` or `SIP_T38=rtp` makes dmodemd ask for T.38 over
TCP or over RTP instead of UDPTL.

## Media: V.152 and SRTP
In its offers, dmodemd marks the G.711 formats as voice band data
(V.152, `a=gpmd:0 vbd=yes`). A gateway that obeys this mark disables
its echo canceller, comfort noise and silence suppression for the call.
If an offer has a format with this mark, the answer has that format.
The offer also tells, in the `a=maxmptime` of V.152, that dmodemd sends and
receives 20 ms packets. When the far end gives a shorter `a=maxmptime` or
`a=ptime`, dmodemd sends 10 or 5 ms packets. `SIP_V152=no` removes the marks.

On a trunk that loses packets, the lost packets of the far end can go to
the modem as gaps of silence. Then the modem must retrain or
send again. To prevent this, dmodemd offers RFC 2198 redundancy (`red/8000`, the assured
mode of V.152) on all calls. If the far end accepts it, each packet also carries the
two frames before it. Then the modem can make a lost packet from the far end again from the
subsequent packets. These settings change the redundancy:

- `SIP_RED=1` to `3` sets the number of frames that go again
  (each one adds 64 kbit/s).
- `SIP_RED=no` disables redundancy.

A far end that does not accept the offer gets ordinary G.711. At the end of a
call that lost packets or used redundancy, the log tells how much audio
was lost and how many packets were made again.

The jitter buffer has a fixed delay of 60 ms, as V.152 tells (a modem
cannot accept a change in delay during a call). On a trunk where
packets frequently come later than that, `SIP_JITTER=<ms>` (20 to 1000)
makes the delay longer. If a packet does not come, the modem plays silence for it.
If the modem made artificial audio instead, the modem would receive incorrect data with no indication of
the error. With silence, V.42 sees the error and sends the data again.

`SIP_L16` controls 16-bit linear samples (L16/8000, RFC 3551). V.ARC
uses them as the data (V.ARC/L16, refer to [V.ARC in D-Modem](dsp/varc.md)).
By default, dmodemd accepts L16 when an offer has it first.
`SIP_L16=yes` also puts L16 first in the offers of dmodemd.
`SIP_L16=no` disables L16.

`SIP_CODECS` limits the audio formats that dmodemd offers and accepts.
Use it to find the cause of a problem on a trunk. Write the names with
commas or spaces between them: `pcmu` (or `ulaw`, `g711u`), `pcma` (or
`alaw`, `g711a`), `g711` (the two laws), `clearmode`, `l16` and `all`.
By default, dmodemd offers and accepts all of them (`SIP_CLEARMODE` and
`SIP_L16` control CLEARMODE and L16). Thus, the offers of dmodemd have
PCMU and PCMA. Examples:

- `SIP_CODECS=pcmu` offers and accepts only G.711 mu-law. An offer
  without PCMU gets "488 Not Acceptable Here".
- `SIP_CODECS=alaw,clearmode` offers only A-law, and CLEARMODE first for
  `AT+MS=CLEAR`.

When the list has no G.711 law, the offer has L16 or CLEARMODE first. If
the list has a name that dmodemd does not know, dmodemd stops with an
error.

`SIP_V150=yes` adds the modem relay of V.150.1. On a data call with a gateway
that has it, the gateway terminates the modulation of its modem. Then the data
goes as bytes over SPRT, and SPRT sends lost data again. dmodemd
has no modem sound ([docs/specs/v150.md](specs/v150.md)). dmodemd offers modem relay together with the
audio. Thus, a far end without modem relay gets an ordinary call.

dmodemd uses the NSE of Cisco (`X-NSE/8000`, events 192 to 194). A
Cisco IOS gateway with `modem passthrough nse` uses NSE to change a call
from voice to modem passthrough. Thus, the gateway and dmodemd negotiate
modem passthrough at the start of the call. Without NSE, the gateway can
mute the CM of the calling modem (`fax cm suppression`). Then V.8 fails,
and V.90 and V.92 cannot connect.

- **Offer:** the offers of dmodemd have X-NSE in format 100, events
  192-194.
- **Answer:** when an offer has X-NSE, the answer of dmodemd also has it,
  with the payload type of the offer. The answer has only the events 192
  to 194 that are in the offer.
- **Send:** when the modem sends its 2100 Hz answer tone, dmodemd sends
  NSE 192 (up-speed). At the first phase reversal of the tone (ANSam),
  dmodemd sends NSE 193 (echo canceller off). When the far end sends 192
  or 193 first, dmodemd sends the same event back. dmodemd sends each
  event three times, with one timestamp.
- **Receive:** the NSE packets of the far end do not go to the modem as
  audio. At `-d3`, the log shows each event one time. After NSE 194 (back
  to voice), a new answer tone can start passthrough again.

NSE is on by default. Other far ends ignore the X-NSE format. Set
`SIP_NSE=no` to remove X-NSE from the SDP of dmodemd and to stop NSE.

These items are necessary:

- On the gateway: `modem passthrough nse codec g711ulaw` (on the dial
  peer, or in `voice service voip`).
- SIP directly from the gateway to dmodemd. In our tests, Asterisk
  removed X-NSE from the answer, and V.8 failed on each call.

We tested this with a Cisco 3825 (IOS 15.1(4)M12a) and an analogue V.92
modem on an FXS port of the gateway. The modem connected with V.92 at
40000 to 48000 bps.

dmodemd answers in SRTP if the offer of a call is SRTP. This is `RTP/SAVP` (RFC 3711), with its keys in
the `a=crypto` of RFC 4568: AES_CM_128 and AES_256_CM, with 80 or 32 bit
tags. The offers of dmodemd itself are plain RTP. These settings change the behavior:

- `SIP_SRTP=require` offers SRTP and refuses a plain RTP line.
- `SIP_SRTP=no` refuses SRTP.

The keys go in the SDP, and the SIP of dmodemd
is plain UDP. Thus, SRTP keeps the media secret from persons who see only the RTP, but not
from persons who see the SIP. SRTP operates in all builds. The AES of libre
is one of these items:

- The AES of Mbed TLS (a change in the fork of libre of D-Modem, `D-Modem/re`).
- The AES of OpenSSL, with `-DDMODEM_CRYPTO=openssl`.
- The AES of Apple, on the systems of Apple.

## Voice
In voice mode (`AT+FCLASS=8`), `AT+VLS=1` answers a ringing call.
`ATD` dials a call, with these results:

- OK when the far end answers with its 200 OK.
- BUSY on 486, 600 or 603.
- NO ANSWER on 408 or 480, or after S7.
- ERROR on all other responses, because V.253 has no NO CARRIER in voice mode.

The modem listens to the early media of the call (183 Session Progress) and to the line. An
answer tone is the answer, and a busy tone gives BUSY. Some lines do
not signal the answer, for example the line of a PBX module. On such a line, the modem also
finds the answer in these conditions:

- The ringing tone stops for `AT+VRA` after its last ring.
- No ring comes in `AT+VRN`.

The modem reports rings, busy and answer tones as `<DLE>r`,
`<DLE>b`, `<DLE>a` (2100 Hz) and `<DLE>f` (2225 Hz). `ATH` hangs up and
goes back to data mode. When the far end stops a call, the modem reports
`<DLE>l`. This stops a `+VRX` stream (`<DLE><ETX>`, OK). It also stops a `+VTX` or `+VTR`
stream when the voice software stops it.

`AT+VTS` plays tones and DTMF digits in the audio. Its hook flash (`!`)
goes to the far end as an RFC 4733 telephone-event (event 16). dmodemd
offers and accepts telephone-events on all calls. `AT+VTS` with `!` gives an ERROR on
a call where the far end has no telephone-events.

The far end can send DTMF digits as telephone-events. These digits go to the modem as their tones, as they
do on an analogue line. The modem reports the digits that it hears to the
voice software as the `<DLE>` codes of V.253 (`<DLE>5`, then `<DLE>~` when
the digit stops). The modem also does this for the modem and fax tones of RFC 4734. Some
gateways relay these tones as events instead of the audio. These tones are:

- The answer tones (ANS,
  ANSam, with their phase reversals each 450 ms).
- CNG, CT and the V.21 tones.
- The segments of V.8bis.

The modem plays each tone at the level that the event gives. The modem logs these events
but does not play them:

- Events for modulated signals (CI, V.21 preamble, the modulations in use). The audio carries
  these signals.
- The hook flash of the far end. No signal of a line represents it.

Software for the voice modems of Rockwell or US Robotics (Unimodem/V,
the `Rockwell` and `US_Robotics` drivers of vgetty) can use their older
commands instead:

- `AT#CLS=8`, `#VLS`.
- `#VBS`/`#VSR` (8-bit or 16-bit linear).
- `#VSM=129` (the ADPCM of US Robotics, G.726 at 32 kbit/s, also
  `AT+VSM=133`).
- `#VTX`, `#VRX` and `#VTS`.
- `VCON` when the modem takes the line.

The 2-, 3- and 4-bit ADPCM of Rockwell and the GSM of US Robotics are not
available. Give vgetty `rec_compression 8`.

The pty has no DCD (carrier detect) line. When a call disconnects, the
modem sends `NO CARRIER` and goes back to command mode. Then the modem
reads the data from the pty as commands. The remote end or the line can
end the call while the program sends data. Then the modem discards the
data from the pty until the program sends nothing for 100 ms. Thus, data
that the program sent before it received `NO CARRIER` does not become
commands. A program that was quiet can send a command immediately after
`NO CARRIER`. If the program ends the call itself with `+++` and `ATH`,
the modem does not discard data. To set DTR off, a program sets the
speed of the pty to 0 (`B0`). The modem sees this when it reads the pty
next: it hangs up the call, and it discards the data that waits in the
pty. Thus, write one more character (for example, a CR) after the speed
0, and wait before you set the speed again. A program that sends data
through the pty must stop when it receives `NO CARRIER`. To disable the
`+++` escape, set `S2` to a value above 127 (for example, `ATS2=255`).

## Hosts that can call

With an account and `-L`, the user agent registers. Then it accepts requests (INVITE, OPTIONS) only from the addresses of the registrar. These are the addresses that the responses to the REGISTER requests come from. A request from a different host gets `403 Forbidden`, and the log shows the host. Some providers send calls from hosts that are not the registrar. For such a provider, set `SIP_ACCEPT_FROM` to a list of the hosts. Separate the items with commas or spaces. An item can be an address (`192.0.2.10`, `2001:db8::5`), a network (`198.51.100.0/24`, `2001:db8::/32`) or a host name. The user agent finds the addresses of a host name when it starts. The user agent then accepts requests from the registrar and from the hosts in the list. `SIP_ACCEPT_FROM=any` accepts requests from all hosts (the behavior of earlier versions).

Without an account (`SIP_LOGIN=anonymous`), the user agent accepts requests from all hosts. If you set `SIP_ACCEPT_FROM`, it accepts requests only from the hosts in the list.

The user agent listens for SIP on all the addresses of the machine. To use only some of them, set `SIP_LISTEN_ADDR` to a list of addresses or networks, as for `SIP_ACCEPT_FROM` (for example, `SIP_LISTEN_ADDR=192.168.1.20`). Use the address of the interface toward your provider. If no address of the machine is in the list, dmodemd does not start.

The RTP of a call uses an even UDP port, and its RTCP uses the next port (RFC 3550). Thus a firewall must let both ports through. The media of a call (RTP, UDPTL, SPRT) come only from one address. Packets from the address in the SDP of the far end are always accepted. If the far end sends from a different address (for example, through NAT), the first valid packet sets the address. Then the user agent ignores packets from all other addresses. For T.38 over TCP, the user agent connects only to the host of the SIP peer of the call, to the registrar or to a host of `SIP_ACCEPT_FROM`. It accepts a T.38 TCP connection only from these hosts or from the host in the SDP of the far end. If the media server of your provider is a different host, add it to `SIP_ACCEPT_FROM`.

## Receiving calls
With `-L` (listen), dmodemd registers with the SIP server. Then calls to the account go to the modem. The modem reports `RING`. It answers on `ATA`, or automatically after `ATS0=n` rings. With `AT+VCID=1` (or `AT#CID=1`), the number and name of the caller follow the first `RING`, as caller ID does on a phone line (`DATE`, `TIME`, `NMBR`, `NAME`). The modem takes them from the P-Asserted-Identity or From header of the INVITE. A withheld caller (the Privacy header, an anonymous URI) shows as `P`. In this mode, dialing operates as before.

    # ./build/dmodemd/dmodemd -L

## Dialing
Finally, dial the number of the target system. The call goes to `sip:<number>@<domain>` of `SIP_LOGIN`. The number has only its digits (and `*`, `#`, `+`). The modem removes `ATDT`, `ATDP`, pauses (`,`, `W`) and the dashes and brackets of a formatted number. The modem uses all other text as the name of a SIP user (`ATDalice`).

The modem dials a SIP URI as it is, with or without an account. Examples are `ATDsip:bbs@example.com`, `ATDsips:bbs@example.com:5061`, or `user@host` (`ATDbbs@203.0.113.7`, `ATD5551000@pbx.example.com`). The text after the last `@` is the name or address of a host. (The `@` of V.250, wait for quiet answer, has digits after it.)

The credentials of an account go only to the host of the account. If a URI at a different host asks for them, it gets none. A challenge (401 or 407) gets the credentials only when its realm is a realm of the account: the host of the account, the realm that the registrar sent, or a realm in `SIP_REALM`. If a far end asks with a different realm, it gets no credentials. If your provider uses a realm that is not its host name and you do not register (no `-L`), set `SIP_REALM=<realm>`. You can give more than one realm, separated by commas. A number with no account (`SIP_LOGIN=anonymous`) has no domain, thus the call stops immediately with `NO CARRIER`. A `;` at the end (`ATDsip:bbs@example.com;`) makes a voice call, as for a number. (`ATDL` dials the last number again. Thus, to dial a user whose name starts with an L, use its `sip:`, `ATDsip:lisa@example.com`.) This example shows a connection to the NIST atomic clock:

    atd303-494-4774 
    CONNECT 9600 
    National Institute of Standards and Technology 
    Telephone Time Service, Generator 1b 
    Enter the question mark character for HELP 
                            D  L 
     MJD  YR MO DA HH MM SS ST S UT1 msADV         <OTM> 
    59515 21-10-28 21:40:18 11 0 -.1 045.0 UTC(NIST) * 
    59515 21-10-28 21:40:19 11 0 -.1 045.0 UTC(NIST) * 
    59515 21-10-28 21:40:20 11 0 -.1 045.0 UTC(NIST) * 
    59515 21-10-28 21:40:21 11 0 -.1 045.0 UTC(NIST) * 
    59515 21-10-28 21:40:22 11 0 -.1 045.0 UTC(NIST) * 
    59515 21-10-28 21:40:23 11 0 -.1 045.0 UTC(NIST) *
 
## Softmodem hardware
dmodemd can be the modem of an AC'97 or HD-audio softmodem (the Si3054 type) that Linux still operates through ALSA. It replaces the closed, i386-only slmodemd of Smart Link, on any architecture:

    # ./build/dmodemd/dmodemd -a hw:1

`aplay -l` shows the "Modem" device of the card (an HD-audio modem is a device of the audio card, for example `hw:0,6`). The modem dials in DTMF after the dial tone (`ATX4`). It hears rings and caller ID on hook. It connects at up to V.90 and V.92 as the analogue modem ([V.90 and V.92: the analogue modem](dsp/v90a.md)), and it also does fax and voice.

Some HD-audio modem codecs are Si3054-compatible, but they are not in the list of IDs of the kernel driver. For such a codec, `hda-modem-setup write` gives it the driver (the early patching of snd-hda-intel). A Si3054 gets the line settings of the country through the HD-audio hwdep device of the kernel. [docs/hardware.md](hardware.md) gives the hardware and the limits.

These USB modems do not need a kernel driver:

- The USB modem of Smart Link (SmartUSB56, ST7554). `dmodemd --usb=auto` operates it through libusb. It has caller ID and the ST75951 silicon DAA version, as the Windows driver of Smart Link does them ([docs/smartusb56-windows.md](smartusb56-windows.md)).
- The pico-serial Line, a USB-C phone-line stick made for D-Modem (a Si3056 DAA at 9600 Hz, with caller ID and the line settings of each country).
- The USB 2.0 soft modem of Agere (USB `047e:2892`), on the isochronous stream of its ROM ([docs/agere-usb.md](agere-usb.md)).

We tested this on a simulated line (`ctest -L alsa`). We did not test it on a real codec yet.
