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

## Many calls

One `dmodem-dpbx` answers many calls at the same time. Each call has its
own thread. You can also start more than one `dmodem-dpbx`. D-PBX gives
each new call to the worker with the fewest calls.

## Limits

- `dmodem-dpbx` answers calls. It does not make calls.
- A fax caller and a person who calls (the voice options of a profile)
  get no fax receiver and no voice leg. The call ends.
