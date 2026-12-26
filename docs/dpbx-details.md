# dmodem-dpbx: technical details

This page tells how `dmodem-dpbx` operates. For the installation, refer
to [dmodem-dpbx](dpbx.md).

## Files

| File | Contents |
| --- | --- |
| `frontend/dpbx/dmodem_dpbx.cpp` | The program: the connection, the calls, `dmodem.conf` |
| `frontend/dpbx/bus.h`, `bus.cpp` | The messages of the media bus, version 1 |
| `frontend/dpbx/test/bus_test.cpp` | The test of the messages (label `quick`) |
| `frontend/dpbx/test/call_test.cpp` | Modem, fax and diag calls through the program (label `quick`) |
| `frontend/pbx/dmodem_bridge.c` | The modem call of the PBX modules, which `dmodem-dpbx` uses |

## The media bus

The specification is `docs/media-bus.md` in the D-PBX repository. In
summary:

- Each message has a header of 12 bytes: version (1), type, flags,
  call ID and body length. All integers are big-endian.
- A string is a 2-byte length and then the bytes.
- The types are `Hello`, `Open`, `Audio`, `Event`, `Close`, `Ping` and
  `Pong`.

`bus_test` checks the `Close` example of the specification byte for
byte.

### Fields after version 1

The specification lets a later version add fields at the end of a
body. A reader of version 1 ignores them. `dmodem-dpbx` uses these
fields:

| Message | Field | Contents |
| --- | --- | --- |
| `Hello` | applications (string) | The applications of the worker, with a space between them. `dmodem-dpbx` sends `modem fax faxsend`. `dmodem-dpbx-diag` sends `diag fax faxsend`. |
| `Open` | caller (string), caller name (string), dialled number (string) | The caller ID, the caller ID name and the number that the caller dialled. If the body ends before them, they are empty. |
| `Open` | bearer (string), after the dialled number | The protocol of an ISDN data call: `v120`, `v110 <rate> async` or `v110 <rate> sync`. The worker adds `+B2=9` or `+CBST=<speed>,<0 or 1>` to the init of the profile. Empty: the protocol of the profile (usually X.75). |

The core can use the applications to send a call only to a worker that
has the application of the route. These fields are a proposal for the
D-PBX specification.

## A connection

1. `dmodem-dpbx` connects to the socket and sends `Hello` with role 2
   (worker) and the name `dmodem-dpbx`.
2. It reads the `Hello` of D-PBX (role 1). If the first message is
   different, it stops.
3. It answers each `Ping` with a `Pong`.
4. If the connection ends, all calls end, and `dmodem-dpbx` stops. Use
   a service manager to start it again.

## A call

1. `Open` starts a call. The application selects what answers:

    | Application | Worker | Arguments | What answers |
    | --- | --- | --- | --- |
    | `modem` | both | The profile (default `dpbx`) | The modem |
    | `diag` | `dmodem-dpbx-diag` | The profile, then AT commands | The modem with the statistics of the debug line |
    | `fax` | both | A profile for the fax settings (none: `[general]`) | A fax receiver |
    | `faxsend` | both | The TIFF file to send (no spaces in the path), then optionally a profile for the fax settings | A fax sender, on a call that D-PBX made and the far end answered |

    The codec gives the law: PCMA is A-law; PCMU is mu-law. CLEARMODE
    starts the clear channel pump (an ISDN data call).
2. A thread for the call loads the profile and starts the modem
   (`dmbridge_call_start()`) in answer mode. For `diag`, the AT
   commands after the profile go into the `init` of the profile for
   this call (`dmbridge_diag_init()`), as `DMODEMDIAGINIT` does for
   Asterisk.
3. Each `Audio` message from D-PBX goes into the queue of the call. The
   thread takes one frame, sends it through the modem
   (`dmodem_process_g711()`), and sends the result to D-PBX in one
   `Audio` message. Thus, one frame goes out for each frame that comes
   in. The sequence numbers and timestamps of the frames out start at
   0.
4. When the modems connect, `dmodem-dpbx` sends `Event` (kind 2) with
   the text `CONNECT <rate> <modulation> <protocol>`, for example
   `CONNECT 56000/41333 V92 LAPM`. Then the bridge connects to the
   server or starts the program of the profile
   (`dmbridge_call_serve()`).
5. If a fax machine calls and the profile takes faxes, the bridge
   gives `DMBRIDGE_FAX`. The modem stops, and a fax receiver takes the
   line (refer to [Fax](#fax)).
6. The call ends when the bridge ends, when D-PBX sends `Close`, or
   after 10 seconds with no frame. The modem then sends its goodbye
   (`dmbridge_call_drain()`) while frames come in.
7. `dmodem-dpbx-diag` sends `Event` (kind 4, statistics) with the
   final `STATS` items of the call (`dmbridge_stats_text()`), also for
   a call that did not connect. The items are the same as
   `DMODEMSTATS` (refer to [the debug line](debug-line.md#the-stats-items)).
8. `dmodem-dpbx` sends `Event` (kind 3) and `Close` with cause 16. The
   text of the two is the status of the bridge: `NOCARRIER`, `REMOTE`,
   `LOCAL`, `HANGUP`, `FAX` or `ERROR`.

If the application is not known, `dmodem-dpbx` sends `Close` with
cause 79. If the profile is not in `dmodem.conf` or the modem does not
start, it sends `Close` with cause 47.

## Fax

The fax receiver is `dmodem_fax` of libdmodem in receive mode, on the
G.711 audio. The settings come from `[general]`, then from the profile:
`fax_dir`, `fax_ident`, `fax_max_rate`, `fax_min_rate`, `fax_modems`
and `fax_ecm`. The T.38 settings have no effect.

1. The receiver writes the fax to
   `<fax_dir>/<date>-<time>-<caller>-call<id>.tif`. The caller is
   `unknown` if `Open` has no caller ID.
2. For each new phase of the fax, `dmodem-dpbx` sends `Event` (kind 1)
   with the text `FAX <phase>`.
3. At the end, it sends `Event` (kind 4) with these items:

    | Item | Value |
    | --- | --- |
    | `fax` | `1` |
    | `result` | The error code: `NO_ERROR` if the document came, else for example `NO_RESPONSE`, `TRAINING`, `HANGUP` |
    | `pages` | The pages received |
    | `rate` | The bit rate of the last page |
    | `resolution` | `fine` or `standard` |
    | `ecm` | `yes` or `no` |
    | `remote` | The identity of the sender (TSI), with `_` for each space |
    | `file` | The TIFF file |

The fax sender (`faxsend`) is `dmodem_fax` in send mode. It reads the
file of `Open`, which must be readable by `dmodem-dpbx`. It uses the same
settings, and `fax_header` for the header line of each page. Its
`Event` (kind 4) has `send=1` after `fax=1`, and the same other items:
`pages` are the pages sent, `remote` is the identity of the receiver
(CSI), and `file` is the file that was sent. If the file cannot be
read, `result` is `FILE`.

4. The status of the call is `FAX`. For the application `fax`, a fax
   that failed has the status `FAX <code>`, for example
   `FAX NO_RESPONSE`.

## The program of a profile

A program (`mode = exec`) gets these environment variables, as with the
PBX modules: `DMODEM_CHANNEL` (`call <id>`), `DMODEM_PROFILE`,
`DMODEM_RATE`, `DMODEM_MODULATION`, `DMODEM_PROTOCOL`,
`DMODEM_COMPRESSION` and `DMODEM_CODEC` (`ulaw`, `alaw` or
`clearmode`). If `Open` has the caller fields, it also gets
`DMODEM_CALLERID`, `DMODEM_CALLERNAME` and `DMODEM_DIALED`.

With `dmodem-dpbx-diag`, the control channel of the program has the
commands `STATS`, `RETRAIN`, `RENEG`, `RATE` and `NOISE` (refer to
[the debug line](debug-line.md#the-control-commands)).

## Test

`dpbx_call_test` is the D-PBX core in the test. It starts the worker on
a socket and opens calls. On the far end of each call is a calling
modem or a fax machine of libdmodem. The test sends one frame, then
waits for the frame of the worker. Thus the calls go faster than real
time: the six tests take approximately 7 seconds.

| Test | It checks |
| --- | --- |
| `Hello` | The name and the applications in the `Hello` |
| `ModemCall` | A V.32bis call to a profile with `cat`: `CONNECT`, the data back, cause 16 |
| `FaxLine` | The application `fax`: two pages, the same as sent, the file name, the statistics |
| `FaxCallerOnModemProfile` | A fax machine that calls a modem profile goes to the fax receiver |
| `NoDiagInUsualWorker` | `dmodem-dpbx` refuses `diag` with cause 79 |
| `DiagCall` | `dmodem-dpbx-diag`: `+MS=V22B` after the profile gives a V.22bis call, and the final `STATS` event. The test is skipped if `dmodem-dpbx-diag` is not built. |

```
cmake --build build --target dpbx_call_test dmodem-dpbx-diag
ctest --test-dir build -R DpbxCall
```

The D-PBX repository runs real modem calls through D-PBX in its CI. A
call from `dmodemd` through D-PBX to `dmodem-dpbx`, with the profile
`mode = exec` and `command = /bin/cat`, connected at 56000/41333 (V.92,
LAPM). 4096 random bytes came back without errors, and D-PBX lost no
RTP packets.
