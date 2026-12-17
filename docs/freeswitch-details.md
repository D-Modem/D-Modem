# mod_dmodem: a data modem on a FreeSWITCH channel: technical details

This page gives the technical details for [FreeSWITCH: mod_dmodem](freeswitch.md), the plain-English overview. Read the overview first. This page keeps the full details: the names in the code, the clauses of the Recommendations, the numbers and the test lists.

`mod_dmodem` is the FreeSWITCH version of [Asterisk's app_dmodem](asterisk.md).
It has the same modem and fax, with the applications,
configuration and channel variables of FreeSWITCH. The two modules share the code that
connects the modem to a server or program (`frontend/pbx/dmodem_bridge.c`).

## Overview

The module adds five applications and one API command:

| application | what it does |
|---|---|
| `dmodem [profile][,o]` | Answers the call with a software modem. When the modems connect, it gives the data to a server or program. |
| `dmodem_receive_fax <file> [ident]` | Answers as a fax machine and receives into a TIFF file. |
| `dmodem_send_fax <file>[&file2...] [ident]` | Sends TIFF files as a fax on a call made to a fax machine. |
| `dmodem_fax_detect [seconds] [options]` | Finds a fax machine that calls, and transfers the call to the extension `fax`. |
| `dmodem_fax_gateway <dialstring> [timeout] [options]` | Calls a number, and is a T.38 gateway between the two legs. |
| `dmodem fax show ...` (API) | Shows the faxes that run now, the totals, the settings and the capabilities. |

`dmodem` gives the data to one of three destinations, as the profile in
`dmodem.conf` tells:

- a server over TCP (`mode` `tcp`), for example a BBS;
- a server on a unix socket (`mode` `unix`), for example a login menu;
- a program on a pty (`mode` `exec`), for example `pppd` for dial-up IP, a
  login or a BBS door.

Without a profile argument, `dmodem` uses the profile `default`. One
FreeSWITCH can serve many numbers in many methods:

```xml
<!-- dialplan -->
<extension name="bbs">
  <condition field="destination_number" expression="^5551000$">
    <action application="dmodem" data="bbs"/>
    <action application="hangup"/>
  </condition>
</extension>
<extension name="ppp">
  <condition field="destination_number" expression="^5552000$">
    <action application="dmodem" data="ppp"/>
    <action application="hangup"/>
  </condition>
</extension>
```

```xml
<!-- autoload_configs/dmodem.conf.xml -->
<configuration name="dmodem.conf">
  <settings/>
  <profiles>
    <profile name="bbs">
      <param name="mode" value="tcp"/>
      <param name="host" value="127.0.0.1"/>
      <param name="port" value="2323"/>
    </profile>
    <profile name="ppp">
      <param name="mode" value="exec"/>
      <param name="command" value="exec /usr/sbin/pppd nodetach noauth local lock passive 192.168.77.1:192.168.77.2"/>
    </profile>
  </profiles>
</configuration>
```

[dmodem.conf.xml](../frontend/freeswitch/dmodem.conf.xml) gives all the options.

### Profile params

| param | default | meaning |
|---|---|---|
| `mode` | `tcp` | `tcp`, `unix` or `exec`. |
| `host`, `port` | none | `mode` `tcp`: the server. The two params are necessary. |
| `path` | none | `mode` `unix`: the stream socket of the server. Necessary. |
| `command` | none | `mode` `exec`: the program, run by `/bin/sh -c`. Necessary. |
| `header` | `false` | `tcp` and `unix` only: send the details of the call first (refer to [below](#what-the-server-or-program-sees)). |
| `handoff` | `false` | `unix` with `header` only: give the line of the modem itself to the server (refer to [below](#what-the-server-or-program-sees)). |
| `init` | empty | More AT commands for the modem, in the two directions (for example `+MS=34`). |
| `answer` | `ATA` | The command line with which the modem answers. |
| `law` | `auto` | The G.711 law: `ulaw`, `alaw`, or `auto` for the codec of the channel. |
| `clear` | `auto` | `true`: each call is a clear 64 kbit/s channel (`AT+MS=CLEAR` on the octets of the channel without changes, as for an ISDN data call). FreeSWITCH has no digital-bearer calls. Thus, here `auto` means `false`. |
| `timeout` | `60` | The time in seconds in which the modems must connect. Then (`tcp`, `unix`), the time in seconds in which the server must accept the call. If not, the call stops with `ERROR`. |
| `jitter-buffer` | `60` | The jitter buffer in ms, as in `<settings>` (refer to [The channel](#the-channel)). |
| `fax` | `true` | Receive a calling fax machine as a fax (refer to [Fax](#fax)). |
| `voice` | empty | `exten@context`, `exten` (in the context of the call) or a dial string with a `/`. A person who calls goes to this extension ([freeswitch.md](freeswitch.md#people-and-modems-on-one-number)). |
| `voice-listen` | `3` | The seconds that the modem listens for a person before it answers. `0` disables this. |
| `voice-dsvd` | `false` | V.70 DSVD or V.61 ASVD: `true` sends the voice channel to the `voice` extension when the caller opens it. `open` makes our modem open it immediately. |

A profile can also hold all the fax params of `<settings>`. The module
compares param names without case, and `_` and `-` are the same. The
module refuses a profile that does not have the necessary params of its
mode. Then `dmodem` stops with `dmodem_status` `ERROR`.

### The answer and the call

The modem is first configured with `ATE0Q1S0=0S2=255X3` (no echo, no result
codes, no auto-answer, no `+++` escape, no wait for a dial tone).
Then the `init` of the profile follows. After the `init`, the module
sets `S2=255` and `+DEBC=0` (commands in ASCII) again. When the call
connects, the module sets `S2=255` again. Thus, the `init` and the
`answer` of a profile cannot enable the escape. An `S2` value above 127
disables the escape, as on Hayes modems.

The modem reads data from the server or the program only while the call
is connected. When the call disconnects, the module discards the data
that the modem did not send.

By default, the modem answers with `ATA`. The `answer` param of a profile
gives a different command line. Commands that apply only to the
answering call go before the `A`. For example,
`<param name="answer" value="AT+MS=132;A"/>` answers at V.32bis maximum
(in XML, you do not have to escape the `;`). If the modem does not answer
after the command line, the call stops with `dmodem_status` `ERROR`.

With `dmodem <profile>,o` (or `<profile> o`), our modem is the caller. It
waits for the answer tone of the remote modem. This is for a call that
FreeSWITCH makes to a remote modem, for example:

```
originate sofia/gateway/trunk/5559999 &dmodem(isp,o)
```

Then the server or program of the profile communicates with the remote
BBS or ISP. In `originate`, the comma form does not need quotes. An application argument
with a space must have quotes, as in
`'&dmodem_send_fax(/tmp/doc.tif +1 555 0100)'`.

### The modem

The modem is `libdmodem` ([frontend/dmodemd/dmodem.h](../frontend/dmodemd/dmodem.h)). It
is the modem core of D-Modem (AT commands, V.42 error correction, V.44 or
V.42bis compression) with the open data pumps of `dsp`. It supports:

- V.21, V.22, V.22bis, V.23, Bell 103 and 212A, V.32, V.32bis and V.34;
- V.90 as the digital (server) modem: up to 56000 bit/s downstream to a
  V.90 client modem, when the call is G.711 from end to end;
- V.91 with a different digital modem, for example a different D-Modem.

The module has no binary-only parts.

## Fax

The module is also a group 3 fax machine:

- T.30 on V.17, V.29 and V.27ter, at 2400 to 14400 bit/s;
- pages in MH or MR coding, in TIFF files;
- error correction mode (ECM, T.30 Annex A) when the other machine has
  it. A page goes in blocks of HDLC frames. The receiving machine
  asks again for each frame that a line hit damaged. Thus, the page arrives exactly
  as it was sent.

It is an alternative to mod_spandsp (`txfax`, `rxfax`,
`spandsp_start_fax_detect` and `t38_gateway`). It has the same fax
features as the [Asterisk module](asterisk-details.md#fax). The table in
[Differences from Asterisk](#differences-from-asterisk) gives the
differences.

You can use it in these ways:

- **`dmodem` receives faxes automatically.** If the CNG tone of the calling
  machine, or its V.8 CM of a fax call, comes before a modem connection,
  the call goes to the fax receiver. The receiver writes
  `<fax-dir>/<date>-<time>-<caller>-<uuid>.tif`. The date and time
  are `YYYYMMDD-HHMMSS`, and the caller is the digits and `+` of the caller ID
  (or `unknown`). Then `dmodem_status` is `FAX`. To disable this, set
  the `fax` param of the profile to `false`. This applies only when the
  module answers, not with the `o` option.
- **`dmodem_receive_fax <file> [ident]`** answers as a fax machine and
  receives into the file. If no page comes, it writes no file.
- **`dmodem_send_fax <file>[&file2...] [ident]`** sends TIFF files on a
  call made to a fax machine. To send more than one file in one fax, put
  `&` between the names. The module sends the pages of each file in
  turn. If one of the files is not there, the module sends no fax. For
  example:

  ```
  originate sofia/gateway/trunk/5551234 &dmodem_send_fax(/var/spool/fax/doc.tif)
  ```

  It can send any TIFF of 1-bit pels: uncompressed, G3 1D or 2D, or G4.
  The TIFF can have any width (the module fits it to the 1728 pels of
  the fax) and any resolution. Standard and fine go without changes, and
  the module divides superfine by two. This command makes a TIFF from a PDF:

  ```
  gs -sDEVICE=tiffg4 -r204x196 -o doc.tif doc.pdf
  ```

- **`dmodem_fax_detect [seconds] [options]`** finds a fax machine on an
  incoming call before the call goes to a person or to an IVR (refer to
  [Fax detection](#fax-detection)).
- **`dmodem_fax_gateway <dialstring> [timeout] [options]`** calls a
  number and is a T.38 gateway between the two legs (refer to
  [T.38 gateway](#t38-gateway)).

`ident` is our fax number (the CSI when the module receives, the TSI when it
sends). All the text after the file name is the ident, with the spaces.
Without it, the module uses `dmodem_faxopt_localstationid`, then
`fax_ident`, then the `fax-ident` param.

### Fax detection

`dmodem_fax_detect [seconds] [options]` is the D-Modem equivalent of
`spandsp_start_fax_detect` of mod_spandsp, and of
`DModemFaxDetect()` of the Asterisk module. It answers the call, and
listens for up to `seconds` (default 4, decimals are permitted). It
listens for these signals:

- the calling tone (CNG, 1100 Hz) of a fax machine;
- a request for T.38 from the other end (a re-INVITE).

When it hears one, it does these steps:

1. It sets `dmodem_fax_detected` to `CNG` or `T38`.
2. It sets `dmodem_fax_exten` to the destination number of the call.
3. It sends the event `dmodem::faxdetect` (refer to
   [Fax API and events](#fax-api-and-events)).
4. It transfers the call to the extension `fax` in the same dialplan and
   context (as `transfer fax XML <context>` does). With the option `x`,
   the dialplan continues at the next action.

When it hears no fax machine, it sets `dmodem_fax_detected` to `NONE`,
and the dialplan continues at the next action.

The application does not answer the T.38 request. The fax application
in the extension `fax` answers it. While the application listens, sofia
accepts a T.38 offer (the module sets `fax_enable_t38=true` if it is not
set). Thus, the call must have `fax-t38` enabled and must not have
`fax_enable_t38=false`.

| option | meaning |
|---|---|
| `c` | Listen for the CNG only. |
| `t` | Listen for the T.38 request only. |
| `n` | Do not answer the call. Listen on the early media (pre-answer). |
| `r` | Send a ring tone (440 Hz and 480 Hz, 2 s on and 4 s off) to the caller while the application listens. |
| `x` | Do not transfer the call. The dialplan reads `dmodem_fax_detected` and goes to the fax destination itself. |
| `b` | Listen in the background. Refer to [Fax detection in the background](#fax-detection-in-the-background). |

The arguments can have spaces or commas between them, for example
`dmodem_fax_detect 4 r` or `dmodem_fax_detect 4,r`.

Example:

```xml
<extension name="main">
  <condition field="destination_number" expression="^5551000$">
    <action application="dmodem_fax_detect" data="4 r"/>
    <action application="bridge" data="user/1000"/>
  </condition>
</extension>
<extension name="fax">
  <condition field="destination_number" expression="^fax$">
    <action application="dmodem_receive_fax" data="/var/spool/fax/${uuid}.tif"/>
  </condition>
</extension>
```

#### Fax detection in the background

With the option `b`, the application listens while other applications
run (for example `playback`, `sleep` or an IVR menu):

1. The application answers the call (not with the option `n`), sets
   `dmodem_fax_detected` to `NONE`, and stops immediately. The dialplan
   continues.
2. A media bug on the channel listens to the caller for `seconds`. With
   the option `b`, `seconds` 0 is the full call.
3. When it hears the CNG or a T.38 request, it sets
   `dmodem_fax_detected` and `dmodem_fax_exten`, and sends the event
   `dmodem::faxdetect`. Then it transfers the call to the extension
   `fax` in the dialplan and context that the call has at that time. The
   transfer occurs when the session reads its events, for example during
   a `playback` or a `sleep`, or between two applications.

The options `c` and `t` apply. The options `r` and `x` are not used. A
second `dmodem_fax_detect ... b` on the same channel replaces the first.
Do not use background detection on a call that can go to a person (for
example with `bridge`), because a false detection disconnects that
person.

Example (an IVR):

```xml
<extension name="ivr">
  <condition field="destination_number" expression="^5551000$">
    <action application="dmodem_fax_detect" data="0 b"/>
    <action application="ivr" data="main_menu"/>
  </condition>
</extension>
```

### T.38 gateway

`dmodem_fax_gateway <dialstring> [timeout] [options]` is the D-Modem
equivalent of `t38_gateway` of mod_spandsp, and of `DModemFaxGateway()`
of the Asterisk module. It calls `dialstring` (as `bridge` does) and
waits up to `timeout` seconds (default 60) for the answer. Then it
answers the caller and connects the two legs.

The audio goes through until one leg is on T.38. Then the gateway is
between the two legs (T.38 clause 6):

- It demodulates the fax of the audio leg (CNG, CED, the V.21 frames,
  the TCF, the pages on V.27ter, V.29 and V.17, with or without ECM) and
  sends it as T.38 packets on the T.38 leg.
- It modulates the T.38 packets of the T.38 leg and sends them on the
  audio leg.

The gateway is not a fax machine. The two fax machines do T.30 between
them. The gateway changes only the DIS and the DTC: it removes the V.8
bit (no V.34 through T.38). With `dmodem_faxopt_ecm=no` it also removes
ECM, and with `dmodem_faxopt_maxrate` the faster modems.

A leg goes on T.38 when its end asks for it, or when the gateway asks
for it. When the gateway hears a fax on a leg (its CNG or its V.21
frames), it asks the other leg for T.38. If the other leg refuses or
cannot have T.38, the gateway asks the leg that it heard. When one leg is
on T.38, the gateway refuses the T.38 requests of the other leg.

Each leg has a thread that reads it: the caller in the thread of the
application, the called leg in a new thread. FreeSWITCH transcodes the
audio of each leg to linear samples at 8000 Hz. DTMF goes through until
a leg is on T.38.

| option | meaning |
|---|---|
| `n` | Do not ask for T.38. Only accept the requests of the legs. |
| `d` | Write the pages and the rate to the log. |

The application sets these variables on the caller's channel, and sends
the event `dmodem::faxgwresult` with the same values:

| variable | value |
|---|---|
| `dmodem_faxgw_status` | `SUCCESS` (pages went through T.38), `FAILED` (a leg was on T.38, but no page went through), `AUDIO` (no T.38, the audio went through), or the dial status: `BUSY`, `NOANSWER`, `CONGESTION`, `CHANUNAVAIL`. |
| `dmodem_faxgw_pages` | The pages that the receiver confirmed. |
| `dmodem_faxgw_rate` | The rate of the last DCS, in bit/s. |
| `dmodem_faxgw_ecm` | `true` or `false`. |
| `dmodem_faxgw_t38` | The leg on T.38: `caller`, `called` or `no`. |
| `dmodem_faxgw_audio_id` | The TSI or CSI of the fax machine on the audio leg. |
| `dmodem_faxgw_t38_id` | The TSI or CSI of the T.38 end. |

Example: a SIP trunk with T.38, and an analog fax machine on an ATA
that has no T.38:

```xml
<extension name="fax-ata">
  <condition field="destination_number" expression="^5552000$">
    <action application="dmodem_fax_gateway" data="user/ata-fax 30"/>
    <action application="hangup"/>
  </condition>
</extension>
```

The module sets `fax_enable_t38=true` on the called leg, because
sofia refuses a T.38 offer without it.

### Fax options

Put the options of a fax in the channel variable `dmodem_fax_options`
before `dmodem_send_fax`, `dmodem_receive_fax` or `dmodem`. They are the
same letters as the options of the Asterisk fax applications:

| option | meaning |
|---|---|
| `d` | Write each phase of the fax to the log (level INFO). |
| `f` | If T.38 fails, use the audio. This is the default. The module accepts the letter for compatibility. |
| `F` | Use the audio only. Do not ask for T.38, and do not accept a T.38 request. |
| `z` | `dmodem_send_fax` only: ask for T.38 before the fax starts, as `dmodem_receive_fax` always does. |
| `T` | Use T.38 only. If the channel cannot use T.38, or the other end refuses it or does not answer, the module sends or receives no fax and sets `dmodem_fax_error` to `T38`. |
| `s` | Send a `dmodem::faxstatus` event at each phase and each page. |

You cannot use `F` and `T` together. The module also reads two
variables of mod_spandsp: `fax_verbose=true` is the same as `d`, and
`fax_enable_t38_request=true` is the same as `z`. Example:

```xml
<action application="set" data="dmodem_fax_options=dz"/>
<action application="dmodem_send_fax" data="/var/spool/fax/cover.tif&amp;/var/spool/fax/doc.tif"/>
```

### The fax settings of a call

Channel variables change the fax params for one call. They replace the
params of `<settings>` (and of the profile, for `dmodem`). The names
`dmodem_faxopt_<item>` have the same items as `DMODEMFAXOPT()` of the
Asterisk module (refer to [asterisk-details.md](asterisk-details.md#dmodemfaxopt)):

| variable | value |
|---|---|
| `dmodem_faxopt_ecm` | `yes` or `no`: offer error correction mode. |
| `dmodem_faxopt_maxrate` | The highest rate: 2400, 4800, 7200, 9600, 12000 or 14400. |
| `dmodem_faxopt_minrate` | The lowest rate (same values). |
| `dmodem_faxopt_t38timeout` | The time in ms to wait for the answer to our T.38 request. |
| `dmodem_faxopt_localstationid` | Our fax number (CSI or TSI), up to 20 characters. |
| `dmodem_faxopt_modems` | The modems that can send the pages: a list of `v17`, `v27` and `v29`, with commas between them. |
| `dmodem_faxopt_headerinfo` | The text of the header line on each page that we send, up to 63 characters. |

The module also reads these variables of mod_spandsp. The
`dmodem_faxopt_*` variables replace them:

| variable | the same as |
|---|---|
| `fax_ident` | `dmodem_faxopt_localstationid` |
| `fax_header` | `dmodem_faxopt_headerinfo` |
| `fax_use_ecm` | `dmodem_faxopt_ecm` |
| `fax_disable_v17=true` | no V.17 in `dmodem_faxopt_modems` |

The module writes a value that is not valid to the log, and does not use
it.

### Fax variables

After a fax, `dmodem`, `dmodem_send_fax` and `dmodem_receive_fax` set
these channel variables:

| variable | value |
|---|---|
| `dmodem_fax_status` | `SUCCESS` or `FAILED` |
| `dmodem_fax_result` | the reason as text (for example `no document` when the file could not be read or written) |
| `dmodem_fax_error` | the reason as a code (refer to the table below) |
| `dmodem_fax_pages` | the number of pages |
| `dmodem_fax_rate` | the rate, in bit/s |
| `dmodem_fax_resolution` | `8040x3850` (standard) or `8040x7700` (fine), in pels for each metre |
| `dmodem_fax_remote` | the other machine's number |
| `dmodem_fax_ecm` | `true` when the call used error correction mode, if not `false` |
| `dmodem_fax_t38` | `true` when the fax went over T.38, if not `false` |
| `dmodem_fax_session` | the number of the fax session (it increases by one for each fax) |
| `dmodem_fax_file` | the file (or the files, with `&` between them) |

The codes of `dmodem_fax_error` are the same as the codes of the
Asterisk module (refer to
[asterisk-details.md](asterisk-details.md#fax-variables)): `NO_ERROR`,
`NO_FAX`, `INCOMPATIBLE`, `TRAINING`, `NO_RESPONSE`, `PAGE`, `HANGUP`,
`DOCUMENT`, `FILE` and `T38`.

The module also sets the result variables of mod_spandsp, for dialplans
and scripts that were written for `txfax` and `rxfax`. Set the param
`fax-res-vars` to `false` to stop this.

| variable | value |
|---|---|
| `fax_success` | `1` or `0` |
| `fax_result_code` | the nearest code of spandsp (`T30_ERR_...`): 0 for `NO_ERROR`, 2 for `NO_FAX`, 6 for `TRAINING`, 8 for `INCOMPATIBLE`, 21 for `NO_RESPONSE`, 41 for `DOCUMENT` and `FILE`, 48 for `PAGE`, 49 for `HANGUP`, 13 for the other codes |
| `fax_result_text` | the same as `dmodem_fax_result` |
| `fax_document_transferred_pages` | the number of pages |
| `fax_transfer_rate` | the rate, in bit/s |
| `fax_ecm_used` | `on` or `off` |
| `fax_t38_status` | `negotiated` or `off` |
| `fax_image_resolution` | `204x196` (fine) or `204x98` (standard) |
| `fax_local_station_id` | our fax number |
| `fax_remote_station_id` | the other machine's number |
| `fax_filename` | the file |

### Fax params

These params go in `<settings>` or in a profile. `dmodem_send_fax`,
`dmodem_receive_fax`, `dmodem_fax_detect` and `dmodem_fax_gateway` read
only `<settings>`.

| param | default | meaning |
|---|---|---|
| `fax-dir` | FreeSWITCH's storage directory + `/fax` | Where `dmodem` puts the faxes it receives. |
| `fax-ident` | empty | Our fax number (CSI and TSI). |
| `fax-modems` | `v17,v27,v29` | The modems that can send the pages. |
| `fax-header` | empty | The text of the header line on each page that we send. Empty: no header line (refer to [asterisk-details.md](asterisk-details.md#page-header-line)). |
| `fax-max-rate` | `14400` | The fastest rate. |
| `fax-min-rate` | `0` (none) | The lowest rate. The fax stops if the two machines cannot use this rate or a higher rate. |
| `fax-ecm` | `true` | Offer error correction mode (`false`: do not offer it). |
| `fax-t38` | `true` | Use T.38 when the channel does (`false`: keep the faxes on the audio). |
| `fax-t38-timeout` | `6000` | The time in ms to wait for the answer to our T.38 request. |
| `fax-res-vars` | `true` | Also set the result variables of mod_spandsp (`fax_success` and the other variables). |

### Fax API and events

The API command `dmodem` is the D-Modem equivalent of the `fax show`
commands of the Asterisk module. Use it in `fs_cli` or through the event
socket:

| command | what it shows |
|---|---|
| `dmodem fax show sessions` | One line for each fax that runs now: the session number, the channel, the direction, T.38, the pages, the rate, the time and the phase. |
| `dmodem fax show session <id>` | All the details of one fax that runs now. |
| `dmodem fax show stats` | The totals since the module loaded: the sessions now, the attempts to send and to receive, the completed faxes, the failed faxes and the number of failures for each `dmodem_fax_error` code. |
| `dmodem fax show settings` | The fax params of `<settings>`. |
| `dmodem fax show capabilities` | What the fax machine can do. |

The module sends these `CUSTOM` events. Each event has the data of the
channel (for example `Unique-ID` and `Caller-Caller-ID-Number`):

| subclass | when | headers |
|---|---|---|
| `dmodem::txfaxresult` | At the end of each fax that the module sends. | `Fax-Session`, `Fax-Status`, `Fax-Error`, `Fax-Result-Text`, `Fax-Pages`, `Fax-Rate`, `Fax-Resolution`, `Fax-ECM`, `Fax-Transport`, `Fax-Local-Station-ID`, `Fax-Remote-Station-ID`, `Fax-File` |
| `dmodem::rxfaxresult` | At the end of each fax that the module receives. | The same headers. |
| `dmodem::faxstatus` | With the option `s`: at each phase and each page. | `Fax-Session`, `Fax-Operation`, `Fax-Phase`, `Fax-Pages`, `Fax-File` |
| `dmodem::faxdetect` | When `dmodem_fax_detect` stops, or when the background detection hears a fax. | `Fax-Detected` |
| `dmodem::faxgwresult` | At the end of `dmodem_fax_gateway`. | `Fax-Gateway-Status`, `Fax-Pages`, `Fax-Rate`, `Fax-ECM`, `Fax-T38-Leg`, `Fax-Audio-Station-ID`, `Fax-T38-Station-ID` |

The module sends `dmodem::txfaxresult` or `dmodem::rxfaxresult` also
when a fax cannot start (for example, the file is not there). Then
`Fax-Status` is `FAILED`. To get the events in `fs_cli`, use
`/event plain CUSTOM dmodem::txfaxresult dmodem::rxfaxresult`.

### T.38

T.38 carries fax as data packets over IP instead of as audio. On a SIP
channel, the faxes change to T.38 when the channel changes, as
the `txfax` and `rxfax` of mod_spandsp do:

- `dmodem_receive_fax` asks for T.38 one second after it starts, that is,
  immediately after the answer. (A re-INVITE sent sooner can cross the
  ACK of the call. Then FreeSWITCH gets a 491 and hangs up.) It waits up
  to `fax-t38-timeout` ms (6 s) for the answer, with silence on the line.
  If T.38 is refused or there is no answer, the fax goes on the audio
  (the option `T` stops the fax).
- `dmodem_send_fax` with the option `z` (or `T`) asks for T.38 in the
  same method.
- `dmodem_send_fax` accepts T.38 when the other end asks for it, until
  the first page has gone. After that, the fax stays on the audio. (The
  same rule applies to a receiver.)
- `dmodem` accepts a T.38 offer that arrives before the modems connect
  as a calling fax machine (for example, the offer of a gateway). For
  this, the module must answer the call, with `fax` and `fax-t38`
  enabled. When `dmodem` hears a fax machine on the audio, it asks for
  T.38 in the same method as `dmodem_receive_fax`.

FreeSWITCH refuses a T.38 offer on a channel without
`fax_enable_t38=true`. Thus, the module sets that variable for the call
when it is not set. A call with `fax_enable_t38=false` keeps its fax on
the audio.

Over T.38, the fax machine is a T.38 terminal (the terminal of libdmodem) on the
UDPTL of sofia:

- When we ask, we offer version 0, with UDP redundancy. When the other
  end asks, we answer with up to version 3, and with redundancy or none,
  as the other end asked.
- We accept UDPTL packets of up to 400 octets.
- A clock of the module itself (a timer thread,
  as in mod_spandsp) paces the packets, in 20 ms steps.

At the end of a fax that went over T.38, the log shows `over T.38`.

### Differences from Asterisk

The two modules have the same fax machine, gateway and detector (from
libdmodem). The PBX interfaces are different:

| feature | Asterisk (`app_dmodem`) | FreeSWITCH (`mod_dmodem`) |
|---|---|---|
| Send and receive | `DModemSendFax()`, `DModemReceiveFax()` | `dmodem_send_fax`, `dmodem_receive_fax` |
| Fax options | the third argument of the application | the channel variable `dmodem_fax_options` (the ident can have spaces, thus the options cannot follow it) |
| Fax settings of a call | `DMODEMFAXOPT(item)` (a dialplan function that reads and writes) | the channel variables `dmodem_faxopt_<item>`; read the results from the `dmodem_fax_*` variables |
| Compatible variables | the variables of `res_fax` (`FAXSTATUS`, `FAXPAGES` and the other variables) | the variables of mod_spandsp (`fax_success`, `fax_result_code` and the other variables); the module also reads `fax_ident`, `fax_header`, `fax_use_ecm`, `fax_disable_v17`, `fax_verbose` and `fax_enable_t38_request` |
| Fax detection | `DModemFaxDetect()`: goes to the `fax` extension only if the context has one. In the background, it continues to listen until the call is in a context with a `fax` extension. | `dmodem_fax_detect`: always transfers to the extension `fax` (FreeSWITCH cannot examine a dialplan before it routes a call). Use the option `x` and your own conditions if the context has no `fax` extension. |
| Background detection | a frame hook | a media bug; the transfer occurs when the session reads its events |
| Ring tone (option `r`) | the `ring` tone of the tone zone of the channel | a 440 Hz and 480 Hz tone that the module makes |
| T.38 gateway | `DModemFaxGateway()`, IFP packets from the UDPTL of Asterisk | `dmodem_fax_gateway`, UDPTL packets with the redundancy of libdmodem |
| After a T.38 fax | the module asks the channel to go back to audio | the call stays on T.38 (as with mod_spandsp) |
| Totals and sessions | the CLI `dmodem fax show ...` and the AMI actions `DModemFaxSessions`, `DModemFaxSession`, `DModemFaxStats` | the API command `dmodem fax show ...` (in `fs_cli` and through the event socket) |
| Events | AMI `DModemSendFax`, `DModemReceiveFax`, `DModemFaxStatus` | `CUSTOM` `dmodem::txfaxresult`, `dmodem::rxfaxresult`, `dmodem::faxstatus`, `dmodem::faxdetect`, `dmodem::faxgwresult` |
| Web interface | the [FreePBX module](freepbx.md) (fax to email, email to fax, User Manager, UCP) | none. FusionPBX and other FreeSWITCH interfaces have their own fax pages, which use mod_spandsp. |

## The channel

The modem must have the audio of the line without changes:

- **G.711 only, with no transcoding.** Use PCMU or PCMA. The `law` param
  selects the law. `auto` uses the codec of the channel. If the channel
  has a different codec, or the other law, the module asks FreeSWITCH for
  linear (L16) audio, and FreeSWITCH transcodes. The module logs a
  warning (`transcoding`). With transcoding, V.90 is not possible and
  V.34 is slower. For a SIP
  trunk, put G.711 first or alone in the codec preferences of the profile:
  `<param name="inbound-codec-prefs" value="PCMU"/>`, and the same for
  outbound.
- **No processing on the path.** No echo cancellation, silence
  suppression or comfort noise (`suppress-cng`), and no media bugs that
  change the audio. A call recording has no bad effect, because
  FreeSWITCH decodes and encodes G.711 again without loss.
- **A jitter buffer.** FreeSWITCH reads the RTP of a channel on a clock tick.
  Without a jitter buffer, a packet that is some ms late is not
  available at the tick. Then the modem gets a frame of silence, and from that time each frame is one
  frame late. This slip makes V.32bis and V.34 lose their training.
  Thus, the three applications put a 60 ms jitter buffer on the channel,
  without packet loss concealment (`rtp_jitter_buffer_plc=false`).
  `jitter-buffer` in `<settings>` or a profile changes its length in ms
  (0: none). The `jitterbuffer_msec` of a channel has priority.
- **A steady RTP stream.** Packet loss and clock slips cause line
  errors. V.42 sends the data again, but these errors can stop a fast
  connection. A missing packet or a comfort-noise frame goes to the modem as silence.

## Building

The module builds outside the FreeSWITCH tree, with the remaining parts
of D-Modem, against an installed FreeSWITCH. CMake finds FreeSWITCH by its
`freeswitch.pc`, through pkg-config, or in
`/usr/local/freeswitch/lib/pkgconfig` for a source install. Without it,
CMake does not build the module (`DMODEM_FREESWITCH`, enabled by
default, but not on Windows).

```
cmake -B build                      # in the top directory
cmake --build build --target mod_dmodem
cmake --install build --component freeswitch   # the module, and dmodem.conf.xml in autoload_configs
fs_cli -x "load mod_dmodem"
```

To load the module when FreeSWITCH starts, add
`<load module="mod_dmodem"/>` to `modules.conf.xml`.

CMake options for other locations:

- `-DFREESWITCH_PKGCONFIG=<dir>` for a `freeswitch.pc` in a different
  location;
- `-DFREESWITCH_MODULES_DIR=...` and `-DFREESWITCH_CONF_DIR=...` for the
  locations where `cmake --install` puts the module and the sample
  configuration (by default, the directories that `freeswitch.pc` gives).

We tested it with FreeSWITCH 1.11.3 built from source, with sofia-sip
1.13.19 and the spandsp of the repository of FreeSWITCH (3.1.1, which 1.11
asks for). `test/build_freeswitch.sh <prefix>` builds that, with the
modules that the tests must have, into `<prefix>` (as CI does). Then use
`-DFREESWITCH_PKGCONFIG=<prefix>/lib/pkgconfig` for the build and
`FS_PREFIX=<prefix>` for the test scripts.

The module reads the profiles on each call. It reads `debug` when the module
loads.

Each call runs its modem in the thread of the session. The only limit
on the number of calls is the CPU: a V.34 or V.90 call uses some
percent of a core.

## What the server or program sees

The server or program sees nothing until the modems are connected. Then
it gets the bytes from the remote modem, after V.42 and V.44 or V.42bis.
A server in `mode` `unix` (a stream socket at `path`) gets exactly the
same data as a server in `mode` `tcp`.

The module does not let a server or program write far ahead of the
line. It operates as a host on a serial port with RTS/CTS flow control,
and the modem operates as a physical modem does. The modem has a DTE
buffer of 4096 bytes. When 3968 bytes (97%) wait for the line, the
modem sets CTS off, and the module stops reading from the server. The
socket or pty then stops the writes of the server. When the buffer is
half empty (2048 bytes), the modem sets CTS on again. The USRobotics
Courier firmware uses the same percentages for its 16 KB buffer. At
1200 bit/s, 4096 bytes are approximately 30 s of data. At 33600 bit/s,
they are approximately 1 s.
V.42 (LAPM) can also hold up to 1920 bytes in its window (15 frames of
128 bytes), as in a physical modem.

The send buffer of the server can also hold data, and the module cannot
make this buffer smaller. Data in this buffer goes to the line before a
cancel from the caller (for example, a ZMODEM cancel) has an effect.
Thus, a server that sends much data (for example, files) must set a
small `SO_SNDBUF` on its socket, for example 8 KB. Then the server sees
the line rate, its idle timers operate correctly, and a cancel has an
effect when the modem buffer is empty. Without this:

- `mode` `tcp`: the module gives a small TCP window and asks for small
  segments (536 bytes). This makes the send buffer of the server
  smaller, but not small. In a test with the server on the same Linux
  host, the buffer held approximately 130 KB (approximately 3 MB
  without the small segments).
- `mode` `unix`: the send buffer of the server is the system default (on
  Linux, approximately 200 KB).

With handoff, the server writes directly to the pty of the modem. The
module does not limit this data.

How the call stops:

- When the server or program stops its side (closes the socket, or the
  program stops), the module hangs up when all the data that it sent
  last is on the line: when nothing is left to send and a minimum of 1 s has passed, or
  after 30 s at most. Then the modem sends its disconnect on the line:
  the LAPM DISC and, at V.34 and higher, the cleardown. This takes a
  maximum of 4 s (usually less than 0.5 s). The remote modem usually
  hangs up the call after this. Thus, the channel can hang up before
  `dmodem` returns, and the dialplan then stops. Read `dmodem_status`
  in an `api_hangup_hook`.
- When the remote modem hangs up, the module closes the socket, or hangs
  up the pty (the program gets SIGHUP). If a program continues to run 5 s
  after the SIGHUP, the module stops it with SIGKILL.

A program in `mode` `exec` gets the pty as its stdin, stdout, stderr and
controlling terminal, in raw mode. Its environment has:

| variable | value |
|---|---|
| `DMODEM_CHANNEL` | the FreeSWITCH channel's name |
| `DMODEM_UUID` | its uuid |
| `DMODEM_PROFILE` | the profile |
| `DMODEM_RATE` | the connect rate, transmit/receive bit/s |
| `DMODEM_MODULATION` | the modulation of the connection, as the `Modulation:` line of `CONNECT` gives it: `V34`, `V90`, `V92`, `K56Flex`, `V32bis` and so on |
| `DMODEM_PROTOCOL` | the error correction of the connection, as the `Protocol:` line of `CONNECT` gives it: `LAPM`, `MNP` or `NONE` (also `X.75`, `V.120` and others on special calls) |
| `DMODEM_COMPRESSION` | the data compression of the connection, as the `Compression:` line of `CONNECT` gives it: `V42bis`, `V44`, `MNP5` or `NONE` |
| `DMODEM_CALLERID` | the caller's number (`caller_id_number`) |
| `DMODEM_DIALED` | the number dialled (`destination_number`) |
| `DMODEM_CONNECTED` | when the modems connected, in Unix time |
| `DMODEM_PEER` | the address the call came from by SIP (`sip_network_ip`), or empty |
| `DMODEM_CODEC` | the codec of the channel (`read_codec`), for example `PCMU` |
| `DMODEM_CALLERNAME` | the caller ID name (`caller_id_name`), or empty |
| `DMODEM_CONTROL` | `3`: the control channel of the program, on its file descriptor 3 (see below) |

The program can send commands to the modem on its file descriptor 3, the
control channel. Send one command on each line. The module sends `OK` or
`ERROR` on the same descriptor for each line. There is one command:

| Command | Function |
|---|---|
| `X2UP=<mode>,<enable>,<disable>` | Start the USRobotics remote feature upgrade now, as `AT+X2UP` does at the start of a call ([the x2 upgrade host](proprietary/x2-upgrade.md)). The modem sends its `+X2UP:` line to the program on the pty. `ERROR` if the call has no V.42 (LAPM) link, or if an exchange is in progress. |

The diagnostic module `mod_dmodem_diag.so` (application `dmodem_diag`)
has more commands: `STATS`, `RETRAIN`, `RENEG`, `RATE` and `NOISE`.
Refer to [the debug line](debug-line.md#the-control-commands).

A server (`tcp` or `unix`) has no control channel.

A server has no environment. Instead, with `header` `true` in a `tcp` or
`unix` profile, the module first sends the same variables on the
connection:

1. One `NAME=value` on each line (a line break in a value changes to a
   space).
2. An empty line.
3. The bytes of the caller.

```
DMODEM_CHANNEL=sofia/internal/5559999@192.0.2.1
DMODEM_UUID=6f1c0b9e-1d2a-4b0e-9a57-3c2d8e4f5a61
DMODEM_PROFILE=menu
DMODEM_RATE=33600/31200
DMODEM_MODULATION=V34
DMODEM_PROTOCOL=LAPM
DMODEM_COMPRESSION=V42bis
DMODEM_CALLERID=5559999
DMODEM_DIALED=5551000
DMODEM_CONNECTED=1791666309
DMODEM_PEER=192.0.2.1

```

[`dmodem-login`](https://github.com/D-Modem/login) uses these variables. It
gives a login (from a text file, LDAP, SQL or PAM) and a menu of a BBS,
PPP and a shell. It starts each of these items with the credentials of
the caller and these details of the call. It runs as a `mode` `exec` program for each
call, or as one server for all calls (`dmodem-login -serve`) behind a
`mode` `unix` profile with `header` `true`.

Each call is a separate connection to the server of the profile. Many
callers at the same time on one `dmodem-login -serve` (or a BBS) socket
are many connections, each with its own header.

With `handoff` `true` also (`unix` and `header` only), the module
puts the modem on a pty. It gives the terminal of the pty to the server
and does not copy bytes to it. The header goes over the connection with
the descriptor attached (`SCM_RIGHTS`). From then, the server, and
all that it runs on that terminal (a login session, a shell, pppd), is
on the line of the modem itself, as on a serial port. The connection
carries nothing more. It stays open while the session continues. When
the server closes it, the module waits until the last data from the
server goes out, then hangs up (`LOCAL`).
When the remote modem goes, the server sees its end of the line close.
The server must expect the descriptor (`dmodem-login -serve` and the
`handoff` listeners of the BBS do). A server that does not expect it
gets the header and nothing after it.

When it returns, `dmodem` sets these channel variables:

- `dmodem_status`:
  - `NOCARRIER`: the modems did not connect (also in the
    `timeout` of the profile);
  - `REMOTE`: the remote modem disconnected;
  - `LOCAL`: the server or program stopped the session;
  - `HANGUP`: the channel hung up;
  - `FAX`: a fax machine called and the fax receiver took the call;
  - `ERROR`: a configuration or system error (no such profile, an
    `answer` line that did not answer, a server that the module could not
    reach, and other errors).
- `dmodem_rate`: the connect rate, transmit/receive bit/s.
- `dmodem_modulation`, `dmodem_protocol` and `dmodem_compression`: the
  modulation, the error correction and the data compression of the
  connection, with the same values as `DMODEM_MODULATION`,
  `DMODEM_PROTOCOL` and `DMODEM_COMPRESSION`.

## Testing

The scripts in `test/` start a private FreeSWITCH. It is the installed
FreeSWITCH (`FS_PREFIX`, default `/usr/local/freeswitch`), with the
module built here and the configuration in `test/freeswitch.xml`: one SIP
profile on 127.0.0.1:5080, G.711 only. The scripts take the binaries from
`build/` (`DMODEM_BUILD` gives a different build directory). They use the
BBS and user scripts of the Asterisk tests (`frontend/asterisk/test/bbs_sim.py`,
`frontend/asterisk/test/sip_call.py`).

```
test/run.sh                       # dmodem calls dmodem over SIP, V.34
test/run.sh AT+MS=122             # V.22bis (also 22, 32, 132, ...)
test/run.sh AT+MS=34 bbsexec      # the BBS as a program on the pty
test/run.sh AT+MS=34 bbsalaw      # the answerer on A-law: transcoded
LAW=alaw test/run.sh              # on PCMA
ANSWER='AT+MS=132;A' EXPECT='ANSWERER .*dmodem_rate=14400/' test/run.sh
                                  # the answer command line: V.32bis
test/sip.sh                       # D-Modem (dmodemd) calls dmodem
INCOMING=1 test/sip.sh            # dmodem calls D-Modem
CODEC=PCMA test/sip.sh            # the same in A-law
test/fax.sh                       # faxes, also against mod_spandsp
T38=yes test/fax.sh               # the same over T.38
```

### run.sh

In `run.sh`, FreeSWITCH calls itself:

- The answering `dmodem` serves the test BBS.
- The calling `dmodem` (`dmodem term,o`) gives its data to a script that
  operates as the user.
- The user reads the banner, sends 20 lines, checks their echoes and logs
  out. Then the BBS closes, and this hangs up the call.

`EXPECT` is a regular expression that a line of the log must match.

### fax.sh

`fax.sh` sends a two-page fax in eight ways, or twelve with `T38=yes`. The
document is the test document that the `fax_doc` program writes. CMake
builds this program from `dsp/test/fax_doc.cpp` into
`build/dsp/test/fax_doc`. The ways are:

1. `dmodem_send_fax` to `dmodem`, which must find the fax machine;
2. `dmodem_send_fax` to `dmodem_receive_fax`;
3. the `txfax` of mod_spandsp to `dmodem`;
4. `txfax` to `dmodem_receive_fax`;
5. `dmodem_send_fax` to `rxfax`;
6. `txfax` with `fax_enable_t38=false` to `dmodem_receive_fax`;
7. with `T38=yes` only: `dmodem_receive_fax` to `dmodem`, which accepts its
   T.38 request before the modems connect as a calling fax machine. The
   two ends are receivers. Thus, there is no document, and the test
   checks only that.
8. `txfax` to `dmodem_fax_detect`, which must hear the CNG and transfer
   the call to the extension `fax` (`dmodem_receive_fax`);
9. `txfax` to an IVR (a `sleep`) with `dmodem_fax_detect` in the
   background, which must hear the CNG and transfer the call to `fax`;
10. with `T38=yes` only: `dmodem_send_fax` with the option `z` to
    `dmodem_fax_detect` with the option `t`. The detector must hear the
    T.38 request, and `dmodem_receive_fax` receives over T.38;
11. with `T38=yes` only: `txfax` on the audio through
    `dmodem_fax_gateway` to `rxfax` over T.38. The gateway must hear the
    CNG and ask the called leg for T.38;
12. with `T38=yes` only: `dmodem_send_fax` through `dmodem_fax_gateway`
    to `rxfax` on the audio. The gateway must hear the DIS and ask the
    caller for T.38.

Each time, it compares the received fax with the sent fax. In 11 and
12, the log must also show that the gateway passed the fax. At the end,
`dmodem fax show stats` must show completed faxes.

- The `rxfax` leg also gets a jitter buffer, for the same reason as
  the module (refer to [The channel](#the-channel)).
- mod_spandsp is configured with no page header and with error correction
  mode. Then the module uses error correction mode.
- By default, the faxes are on the audio. `T38=yes test/fax.sh` enables T.38
  for the two machines (the `fax-t38` of the module, and the
  `enable-t38` and `enable-t38-request` of mod_spandsp). Then it makes
  sure that each fax of the module went over T.38, but not the sixth fax.
  (In 11, the fax machines are both mod_spandsp, and the test examines
  only the gateway.)
  The other end refuses the request of the module, thus that fax stays
  on the audio.
- `CASES="2 5"` runs only those cases. `FAX_MAX_RATE=9600` keeps the
  fax of the module at that rate or slower. `DMODEM_DEBUG=3` puts the DSP
  traces in `freeswitch.log`.

## Debugging

`<param name="debug" value="3"/>` in `<settings>`, with the console or
log file at the DEBUG level, shows the handshake of the modem. (The
levels, as `dmodem.conf.xml` describes them: 0 none, 1 the connection, 3 the
handshake, 5 everything.)
