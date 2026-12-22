# dmodem-dpbx: technical details

This page tells how `dmodem-dpbx` operates. For the installation, refer
to [dmodem-dpbx](dpbx.md).

## Files

| File | Contents |
| --- | --- |
| `frontend/dpbx/dmodem_dpbx.cpp` | The program: the connection, the calls, `dmodem.conf` |
| `frontend/dpbx/bus.h`, `bus.cpp` | The messages of the media bus, version 1 |
| `frontend/dpbx/test/bus_test.cpp` | The test of the messages (label `quick`) |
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

## A connection

1. `dmodem-dpbx` connects to the socket and sends `Hello` with role 2
   (worker) and the name `dmodem-dpbx`.
2. It reads the `Hello` of D-PBX (role 1). If the first message is
   different, it stops.
3. It answers each `Ping` with a `Pong`.
4. If the connection ends, all calls end, and `dmodem-dpbx` stops. Use
   a service manager to start it again.

## A call

1. `Open` starts a call. The application must be `modem`. The
   arguments are the name of the profile (default `dpbx`). The codec
   gives the law: PCMA is A-law; PCMU is mu-law. CLEARMODE starts the
   clear channel pump (an ISDN data call).
2. A thread for the call loads the profile and starts the modem
   (`dmbridge_call_start()`) in answer mode.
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
5. The call ends when the bridge ends, when D-PBX sends `Close`, or
   after 10 seconds with no frame. The modem then sends its goodbye
   (`dmbridge_call_drain()`) while frames come in.
6. `dmodem-dpbx` sends `Event` (kind 3) and `Close` with cause 16. The
   text of the two is the status of the bridge: `NOCARRIER`, `REMOTE`,
   `LOCAL`, `HANGUP` or `ERROR`.

If the application is not `modem`, `dmodem-dpbx` sends `Close` with
cause 79. If the profile is not in `dmodem.conf` or the modem does not
start, it sends `Close` with cause 47.

## The program of a profile

A program (`mode = exec`) gets these environment variables, as with the
PBX modules: `DMODEM_CHANNEL` (`call <id>`), `DMODEM_PROFILE`,
`DMODEM_RATE`, `DMODEM_MODULATION`, `DMODEM_PROTOCOL` and
`DMODEM_COMPRESSION`.

## Test

The D-PBX repository runs real modem calls through D-PBX in its CI. A
call from `dmodemd` through D-PBX to `dmodem-dpbx`, with the profile
`mode = exec` and `command = /bin/cat`, connected at 56000/41333 (V.92,
LAPM). 4096 random bytes came back without errors, and D-PBX lost no
RTP packets.
