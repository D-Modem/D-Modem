# Line equipment quirks

Some equipment on the telephone line changes the signals of a modem. A
router with telephone ports can do this. Then a call can connect at a
lower speed, or it can fail.

When you tell D-Modem which equipment is on the line, it changes its
signals to go through that equipment. This is a **quirk**. Each quirk
is off by default, because each one moves D-Modem away from the
standards.

## How to set a quirk

Use one of these two methods:

- **The environment variable**: start `dmodemd` with
  `DMODEM_QUIRKS=fritzbox`. This sets the quirk for each call, and
  after `ATZ` and `AT&F`.
- **The AT command**: send `AT+QRK=fritzbox` (or `AT+QRK=1`). This
  sets the quirk until the next `ATZ` or `AT&F`. `AT+QRK=0` sets it
  off. `AT+QRK?` shows the current value as a number.

## The quirks

| Name | `+QRK` | Equipment | What D-Modem changes |
|---|---|---|---|
| `fritzbox` | 1 | An AVM FRITZ!Box router between its analogue or ISDN ports and VoIP | It sends its V.8 answer tone at 2090 Hz, not 2100 Hz. Without this quirk, many modems that call D-Modem through the router connect in V.32bis (14400 bit/s), or do not connect. |

With a FRITZ!Box, also disable T.38 in the router.

## Status

There is one quirk now. To add a quirk for other equipment, refer to
[the technical details](quirks-details.md).
