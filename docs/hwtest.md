# Tests against a physical modem

The hardware test calls a physical modem from D-Modem, and calls D-Modem
from the physical modem. The physical modem is on a different machine,
for example a Windows XP PC with a Diamond SupraMax 56K USB. For each
modulation, the test makes the call, sends data in the two directions,
stops the call and reads the call statistics of the two modems.

The tests in [Building and testing](testing.md) use simulated lines and
emulated modems. This test uses a real line card and a real modem. Thus,
it finds problems that a simulation cannot show: the analogue path of the
telephone adapter, the clock of a real codec and the firmware of a real
modem.

For the protocol of the agent, the profiles, the test matrix and the
result files, refer to [the technical details](hwtest-details.md).

## The parts

```
  PC 1 (Linux)                        PC 2 (Windows XP or Linux)
 +-------------------------+        +---------------------------+
 | hwtest.py               |  TCP   | modem-agent.py            |
 |   |  pty                |<------>|   |  COM3                 |
 | dmodemd -L  (SIP)       |  7356  | physical modem (USB/RS232)|
 +-----|-------------------+        +-----|---------------------+
       | SIP + RTP (G.711)                | telephone cable (RJ11)
       +-----------> ATA (SIP to FXS port) <---+
```

| Part | Machine | What it does |
|---|---|---|
| `dmodemd` | PC 1 | D-Modem. It sends and receives calls on SIP. |
| `tools/hwtest/hwtest.py` | PC 1 | It runs the test matrix. It operates dmodemd through its pty. |
| `tools/hwtest/modem-agent.py` | PC 2 | It operates the physical modem on its serial port for `hwtest.py`. |
| ATA (analogue telephone adapter) | the LAN | It connects SIP to an analogue telephone line (an FXS port). The physical modem connects to this port. |

The ATA is the telephone exchange of the test. Its FXS port gives
the dial tone, the ring signal and the line current to the modem. It
converts the analogue line to G.711 one time. Thus, D-Modem is the
digital end of a V.90, V.92 or K56flex call, as the equipment of an
internet provider was.

## What is necessary

- An ATA with an FXS port, for example a Grandstream HT801/HT802, a Cisco
  SPA112 or a Linksys PAP2T. If possible, use an ATA that can disable its
  echo canceller, its silence suppression and its jitter buffer
  adaptation.
- A PBX between the ATA and dmodemd is optional. Asterisk and FreeSWITCH
  are satisfactory if they do not transcode. Use only G.711 (PCMU or
  PCMA) on all the path.
- PC 1: Linux with a build of dmodemd and Python 3.4 or later.
- PC 2: Python 3.4 or later and the driver of the modem. Python 3.4.4 is
  the last release for Windows XP. The agent needs no other package.
- A TCP connection from PC 1 to PC 2 on port 7356 (or a different port).

## How to prepare the physical modem

1. Install the driver of the modem on PC 2.
2. Connect the telephone cable from the modem to the FXS port of the ATA.
3. Find the serial port of the modem. On Windows, look in the Device
   Manager (Modems, Properties, Advanced). On Linux, look for
   `/dev/ttyUSB*`, `/dev/ttyACM*` or `/dev/ttyS*`.
4. Close all other programs that use the port (for example HyperTerminal).
5. Copy `modem-agent.py` and `modemlink.py` from `tools/hwtest/` into
   one folder on PC 2.

> **CAUTION: DO NOT CONNECT THE MODEM TO THE TELEPHONE LINE OF A
> TELEPHONE COMPANY FOR THIS TEST.** The test makes many calls. Connect
> the modem only to the FXS port of the ATA.

### The Diamond SupraMax 56K USB

This modem is a Conexant HCF modem (USB ID 045a:0b68). Its controller
code is in the host driver. Thus, it operates only with the Diamond or
the Conexant driver on Windows 98, 2000 or XP. Use one of these
configurations:

- An old PC with Windows XP.
- A virtual machine with Windows XP and USB pass-through (for example,
  VirtualBox with the extension pack, or QEMU with `-device
  usb-host,vendorid=0x045a,productid=0x0b68`).

Use the `conexant-hcf` profile for this modem.

## How to configure the ATA and dmodemd

1. Configure the FXS port of the ATA:
   - Codec: PCMU (in North America and Japan) or PCMA. Disable all other
     codecs.
   - Disable the echo canceller, the silence suppression (VAD) and the
     comfort noise.
   - Set a fixed jitter buffer, if the ATA has this setting.
   - Enable the modem or fax pass-through mode (V.152), if the ATA has
     it. This mode does some of the items above automatically.
2. Configure the call path from the ATA to dmodemd. Use one of these
   methods:
   - **Direct IP calls.** Set a dial plan on the ATA that sends one number
     (for example `100`) to `sip:dmodem@<PC 1>:5060`. Then dmodemd calls the
     ATA at `sip:modem@<ATA>:5060`.
   - **A PBX.** Register the ATA and dmodemd on the PBX. Give each one an
     extension number.
3. Start dmodemd on PC 1:

       SIP_LOGIN=anonymous ./build/dmodemd/dmodemd -L

   If you use a PBX, set `SIP_LOGIN=<user>:<password>@<pbx>` instead.
   The modem is on `/dev/ttyDM0`.

4. Do a manual call first. Use a terminal program on the two modems.
   Dial from the physical modem with `ATX3DT100`, and answer with `ATA` on
   `/dev/ttyDM0`. If this call does not connect, the test cannot connect.

## How to run the test

1. On PC 2, start the agent. Set a token (a shared password):

       python modem-agent.py --port COM3 --listen 0.0.0.0:7356 --token abc -v

2. On PC 1, read the identification of the two modems:

       python3 tools/hwtest/hwtest.py --dmodem /dev/ttyDM0 \
           --agent 192.168.1.20:7356 --token abc --probe

   The answers go into `probe.json` in the output folder.

3. On PC 1, run the full test matrix:

       python3 tools/hwtest/hwtest.py --dmodem /dev/ttyDM0 \
           --agent 192.168.1.20:7356 --token abc \
           --hw-profile conexant-hcf \
           --dial-dmodem 100 --dial-hw sip:modem@192.168.1.30

   `--dial-dmodem` is the number that the physical modem dials.
   `--dial-hw` is the number or the SIP URI that dmodemd dials.

4. Read `summary.md` in the output folder (`hwtest-<date>-<time>/`).

> **CAUTION: THE AGENT LETS EACH CLIENT WITH THE TOKEN OPERATE THE
> MODEM.** Use `--listen` only on a trusted LAN. Always set `--token`.

If the physical modem is on the same machine as dmodemd, you do not need
the agent. Use `--hw-port /dev/ttyUSB0` instead of `--agent`.

## Useful options

| Option | What it does |
|---|---|
| `--mode v90 --mode k56flex` | Run only the cases of these modulations. |
| `--case 'v34-*'` | Run only the cases with these names. |
| `--repeat 10` | Run each case 10 times. Use this to find problems that occur at random. |
| `--bytes 200000` | Send more data in each direction. The default is 20000 bytes. |
| `--list` | Print the selected cases, and stop. |
| `-v` | Print the AT commands and the results of the two modems. |

The exit code is 0 if all the runs passed, and 1 if a run failed.

## The test cases

The default matrix (`tools/hwtest/matrix.json`) has two cases for each
modulation. In one case the physical modem calls (`*-hw-calls`). In the
other case D-Modem calls (`*-dm-calls`).

| Mode | D-Modem | Physical modem (`conexant-hcf`) |
|---|---|---|
| `v92` | `AT+MS=V92`, `ATS117=1` (the digital end) | `AT+MS=V92` |
| `v90` | `AT+MS=V90`, `ATS117=1` | `AT+MS=V90` |
| `k56flex` | `AT+MS=K56`, `ATS117=1` | `AT+MS=K56` |
| `v34` | `AT+MS=V34` | `AT+MS=V34` |
| `v32bis` | `AT+MS=V32B` | `AT+MS=V32B` |
| `v22bis` | `AT+MS=V22B` | `AT+MS=V22B` |
| `v21` | `AT+MS=V21` | `AT+MS=V21` |

A case passes when these conditions are true:

- The two modems send `CONNECT`.
- The modulation (from `+MCR`) is one of the expected modulations.
- All the test data arrives in the two directions, with no errors.

A modem that does not have a modulation answers `ERROR` to its `+MS`
command. The test records this as a setup error and continues. For
example, a SupraMax with V.90 firmware has no V.92. Then the `v92` cases
connect at V.90, and they pass, because their expected modulations are
`V92` and `V90`.

## Test the harness without hardware

A second dmodemd can operate as the physical modem. The `dmodem-client`
profile makes it the analogue end (the client) of the 56k calls. Use a
different SIP port and a different modem name for each dmodemd. The
modem `dmodem1` is on `/dev/ttyDM1`, and `dmodem2` is on `/dev/ttyDM2`:

    SIP_LOGIN=anonymous SIP_PORT=5070 ./build/dmodemd/dmodemd -L dmodem1 &
    SIP_LOGIN=anonymous SIP_PORT=5080 ./build/dmodemd/dmodemd -L dmodem2 &
    python3 tools/hwtest/modem-agent.py --port /dev/ttyDM2 --token t &
    python3 tools/hwtest/hwtest.py --dmodem /dev/ttyDM1 \
        --agent 127.0.0.1:7356 --token t --hw-profile dmodem-client \
        --dial-dmodem sip:a@127.0.0.1:5070 --dial-hw sip:b@127.0.0.1:5080

The unit tests of the harness use two fake modems. They need no dmodemd:

    python3 tools/hwtest/test_hwtest.py
