# MNP 10EC

MNP 10EC (Enhanced Cellular) is a 1996 addition to MNP 10 by Microcom
and Rockwell. It changes the data pump for cellular calls: fades, hand
offs and the limiter of the radio channel. The link layer is the same
as in [MNP 10](mnp10.md).

The data on this page comes from the firmware of the Microcom DeskPorte
FAST+ (U32, revision 4.2). The project files have the full disassembly
(`microcom-deskporte/disassembly/`). An address such as `82:B02C` is a
location in that listing.

## When the modem turns on EC

"EC" is a mode of the data pump. The controller turns it on for one
call. It does not ask the other modem first. These conditions must all
be true:

1. The data pump can do EC. At start-up, the controller reads the part
   number and the revision of the data pump (registers 12h and 00h).
   It finds a capability mask in a table (`7C:A6D6`). Bit 0x20 of the
   mask is EC. On the FAST+, one data pump revision has this bit, and
   the other does not.
2. The LR exchange agrees on the cellular mode. This occurs when the
   other modem sets the cellular bit (0x80) in its parameter 0x0C, or
   when our modem has `AT)M1` to `AT)M3`, or when the number has the
   `K` or `O` dial modifier (`8A:AE24`).

The controller then sets bit 4 of data pump register 01h and keeps an
"EC active" flag (`82:B02C`). It also does this at the start of the
data phase, when the cellular mode is agreed (`94:AB35`).

Thus, an EC modem uses EC also with an MNP 10 modem that has no EC.
This agrees with the Compaq Microcom 4000 guide: "MNP 10EC can be
implemented on just the remote side of a cellular link".

## On the line

The link layer adds very little to MNP 10:

- **LR parameter 8, the 0x20 bit.** The sender's data pump can do EC.
  The DeskPorte sets this bit only when these three conditions are
  true (`8A:B040`):
  - The data pump can do EC (item 1 above).
  - `:T20` bit 5 is set (the default).
  - Our side has the cellular mode (`AT)M` is not 0, or the number
    has the `K` or `O` dial modifier).

  When `:T20` bit 2 removes MNP 10 from the LR, parameter 8 is A3h.
  Thus, it also has the 0x20 bit. We do not know why.
- **The 0x20 bit from the other modem.** The DeskPorte keeps the
  received value (`8A:AD55`), but no code reads this bit. It has no
  effect on the call.
- **The V.42 detection phase.** An MNP 10EC answerer sends the answer
  detection pattern "EM" five times or more, then "EC" (V.42, Appendix
  VI). The DeskPorte originator keeps a flag when two "EM" patterns
  come, and it continues to wait (`5253`). After six "EM" patterns
  with no "EC", the detection phase stops without LAPM.

## What EC changes in the controller

With EC active, the controller does these things:

- **Data pump coefficients.** After each start-up and each retrain
  (`82:B040`, through a hook at `7E:BF5F`), it writes six words of the
  data pump RAM (0AD0h to 0AD4h and 0B47h). The values for V.32bis
  are not the same as the values for V.34. These are probably
  equalizer or timing values. Their meaning is not known.
- **The transmit level.** The MNP 10 cellular mode changes the
  transmit level from the reports of the other modem. With EC active,
  the controller does not do this. The level stays at the start level
  of `AT@M` (`88:A397`, `88:A4F6`).
- **The link errors.** After some retransmissions, the controller
  clears bit 0 of the output port 50h and counts the event
  (`8A:B5C9`, `7C:A3B1`). The function of this bit is not known.
- **The line quality.** The controller reads a different data pump
  RAM word for the line quality (826Fh, not 020Ch) (`90:BFC9`). It
  also changes a count from 12h to 3 (`90:B726`).
- **The connect message.** The message has "CELLULAR EC" in place of
  "CELLULAR" (`84:B286`), for MNP and for LAPM.

The DSP code of the data pump has the remaining changes. The ROM of
the controller does not have them.

## The commands

| Command | DeskPorte | D-Modem |
|---|---|---|
| `AT)M0` to `AT)M3` | 0: no cellular mode. 1 to 3: the cellular mode. | The same |
| `AT@M0` to `AT@M36` | The start level of the cellular transmit level: 0 is -18 dBm, 1 is -30 dBm, 2 is -10 dBm, 10 to 36 is -n dBm | The same. Levels lower than -35 dBm are -35 dBm. |
| `:T20` | Bit 2 removes MNP 10 from the LR. Bit 5 lets the modem use EC. | Not supported |
| Dial modifier `K` | `AT)M1` for this call | The same |
| Dial modifier `J` | `AT*H1` for this call | The same |
| Dial modifier `O` | `\N2)M1@M18*H1` for this call (MNP reliable mode) | The same. Microcom's `\N2` is `\N5` in D-Modem. |

## What the data pump changes probably do

No document gives the data pump changes of MNP 10EC. The patents of
the period give the methods that cellular modems used (refer to
`mnp10ec/patent-research.md` in the project files):

- Transmit de-emphasis and receive post-emphasis, to cancel the
  pre-emphasis and the limiter of the AMPS radio channel (Celeritas,
  US 5,386,590 and US 5,533,048). Rockwell shipped de-emphasis in its
  cellular chipsets from 1995.
- A transmit level that changes with the reports of the other modem
  (Microcom, US 5,241,565). MNP 10 already does this in the link layer.
- A longer time before a carrier loss stops the call, for hand offs
  (Spectrum, US 4,697,281).

These are possible parts of MNP 10EC, not confirmed parts.

## D-Modem

D-Modem has the link layer of MNP 10EC, but not the data pump changes.
Thus, D-Modem operates as a DeskPorte with a data pump that cannot do
EC.

- D-Modem never sets the 0x20 bit of parameter 8. It ignores the bit
  from a peer, as the DeskPorte does.
- The cellular transmit level control always operates (the DeskPorte
  without EC does the same).
- As the V.42 originator, D-Modem ignores the "EM" patterns and accepts
  the "EC" pattern after them (`Link.AdpCellular`). As the answerer, it
  sends "EC" only.
- `AT)M`, `AT@M` and the `K`, `J` and `O` dial modifiers operate as on
  the DeskPorte (`Core.Mnp10DialModifiers`).
- `AT-SEC` is accepted, but has no effect.

A cellular call to D-Modem is usually on a digital network now. Thus,
the radio channel effects that MNP 10EC is for do not occur on most
calls.
