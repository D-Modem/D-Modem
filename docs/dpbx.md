# dmodem-dpbx: D-Modem in D-PBX

`dmodem-dpbx` answers calls of [D-PBX](https://github.com/D-Modem/pbx)
with a modem. D-PBX is a telephone system (PBX) for modems, dial-up
providers and bulletin boards. `dmodem-dpbx` is a separate program. It
connects to D-PBX through the media bus, a unix socket.

When the modems connect, `dmodem-dpbx` sends the data of the call to a
server or to a program, as the PBX modules do. The profiles in
`dmodem.conf` tell where the data goes. They are the same profiles as
for [dmodem-ari](ari.md).

For the protocol and the steps of a call, refer to
[the technical details](dpbx-details.md).

## Installation

1. Build D-Modem. `dmodem-dpbx` is in `build/dpbx/`.

        cmake -B build && cmake --build build --target dmodem-dpbx

2. In the configuration file of D-PBX, set the socket of `app.worker`
   and send a number to it. The arguments are `modem` and the name of
   the profile:

        "routes": {
          "_8XX": { "app": "app.worker", "args": ["modem", "bbs"] }
        },
        "apps": {
          "app.worker": { "socket": "/run/dpbx/bus.sock" }
        }

3. Make the profile in `dmodem.conf`. This example connects each caller
   to a BBS on TCP port 2323:

        [bbs]
        mode = tcp
        host = 127.0.0.1
        port = 2323

4. Start `dmodem-dpbx`:

        dmodem-dpbx -c /etc/dmodem/dmodem.conf -s /run/dpbx/bus.sock -v

You can start `dmodem-dpbx` before or after D-PBX. It tries to connect
again each second until D-PBX is there.

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `-c` | `/etc/dmodem/dmodem.conf` | The file with the profiles |
| `-s` | `dpbx-bus.sock` | The media bus socket of D-PBX |
| `-v` | | More log lines. Give it two times for the lines of the bridge. |

## Fax

A fax machine that calls a modem profile goes to a fax receiver. The
fax goes into the fax folder as a TIFF file. The default folder is
`/var/spool/dmodem/fax`. To change it, set `fax_dir` in `[general]` or
in the profile. To refuse fax callers on a profile, set `fax = no`.

A route with the application `fax` answers as a fax machine at once.
Use it for a fax number or for a fax test line:

    "9930": { "app": "app.worker", "args": ["fax"] }

You can give a profile after `fax`. Then the fax settings of that
profile apply.

The application `faxsend` sends a TIFF file. D-PBX uses it for email to
fax: D-PBX makes the call, and when the far end answers, the worker
sends the file. The `fax_header` setting gives the text of the header
line on each page.

## The debug line

`dmodem-dpbx-diag` is the diagnostic version of `dmodem-dpbx`. It
answers the application `diag`. The caller sees the statistics of the
connection while the call continues, and can start a retrain, change
the rate, and add noise. For the screens and the keys, refer to
[the debug line](debug-line.md).

1. Build it, and build the program of the debug line:

        cmake --build build --target dmodem-dpbx-diag
        cd tools/dmodem-diag && go build -o dmodem-diag .

2. Add the profiles `diag-full` and `diag-slow` of
   `frontend/freepbx/testlines/dmodem-debugline.dmodem.conf` to
   `dmodem.conf`.

3. Add the routes:

        "9920": { "app": "app.worker", "args": ["diag", "diag-full"] },
        "9921": { "app": "app.worker", "args": ["diag", "diag-slow"] }

4. Start `dmodem-dpbx-diag` on the same socket as `dmodem-dpbx`:

        dmodem-dpbx-diag -c /etc/dmodem/dmodem.conf -s /run/dpbx/bus.sock

To select a modulation for the call, put AT commands after the profile,
for example `["diag", "diag-full", "+MS=V34"]`.

Use `dmodem-dpbx-diag` for test lines only. It does more work for each
call than `dmodem-dpbx`.

## Many calls

One `dmodem-dpbx` answers many calls at the same time. Each call has its
own thread. You can also start more than one `dmodem-dpbx`. D-PBX gives
each new call to the worker with the fewest calls.

## Limits

- `dmodem-dpbx` answers calls. It does not make calls.
- A person who calls (the voice options of a profile) gets no voice
  leg. The call ends.
- The fax goes on the audio only. The media bus has no T.38.
- D-PBX must send each call to a worker that has its application. A
  D-PBX that does not do this can send a `diag` call to `dmodem-dpbx`.
  Then the call ends with cause 79. Until your D-PBX does this, connect
  only `dmodem-dpbx-diag` to the socket of the test lines.
