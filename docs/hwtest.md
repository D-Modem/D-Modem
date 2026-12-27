# Tests against a physical modem

The tests in [Building and testing](testing.md) use simulated lines and
emulated modems. To test D-Modem against a real modem and a real line
card, use [modem-test-runner](https://github.com/D-Modem/modem-test-runner)
(`mtr`).

`mtr` is one program with two commands:

- `mtr agent` runs on the machine of the physical modem (Windows 95 to
  Windows 11, or Linux). It operates the serial port of the modem.
- `mtr run` runs on the machine of dmodemd. It operates the pty of
  dmodemd and sends requests to the agent.

An ATA (analogue telephone adapter) connects SIP to the telephone line of
the modem. The ATA converts the analogue line to G.711 one time. Thus,
D-Modem is the digital end of a V.90, V.92 or K56flex call, as the
equipment of an internet provider was.

```
  PC 1 (Linux)                        PC 2 (Windows XP or Linux)
 +-------------------------+        +---------------------------+
 | mtr run                 |  TCP   | mtr agent                 |
 |   |  pty                |<------>|   |  COM3                 |
 | dmodemd -L  (SIP)       |  7356  | physical modem (USB/RS232)|
 +-----|-------------------+        +-----|---------------------+
       | SIP + RTP (G.711)                | telephone cable (RJ11)
       +-----------> ATA (SIP to FXS port) <---+
```

For each modulation, `mtr run` makes a call in the two directions,
sends test data, reads the call statistics and writes a report. The
modulations are V.92, V.90, K56flex, V.34, V.32bis, V.22bis and V.21.

dmodemd needs no special settings for this test. Start it with `-L`, so
that it takes the calls of the ATA:

    SIP_LOGIN=anonymous ./build/dmodemd/dmodemd -L

`mtr` sets the modulation with `AT+MS`. In the 56k modes, it also sets
`ATS117=1`, so that D-Modem is the digital end (refer to
[The 56k client on a SIP line](dsp/sip-client.md)).

For the setup of the ATA and the modem, the options and the result files,
refer to the documentation of modem-test-runner:

- [How to test D-Modem against a physical modem](https://github.com/D-Modem/modem-test-runner/blob/main/docs/usage.md)
- [Building modem-test-runner](https://github.com/D-Modem/modem-test-runner/blob/main/docs/building.md)
- [The protocol and the file formats](https://github.com/D-Modem/modem-test-runner/blob/main/docs/protocol.md)
