# V.ARC: the wideband mode of BinModem

V.ARC is a modem protocol that the BinModem project designed. It is not an
ITU-T Recommendation. Only BinModem and D-Modem use it. "V.ARC" is the name
that BinModem gives it.

V.ARC is for lines that are better than a telephone channel:

- Two sound cards with a cable between them. V.ARC sends more than
  1 Mbit/s on such a line.
- A SIP call between two softmodems. On a G.711 call, V.ARC/G.711 sends
  the codewords of the call as data: 56 832 bit/s in mu-law and
  60 928 bit/s in A-law, in each direction at the same time. If the path
  changes the codewords, V.ARC/DMT (a multicarrier mode) continues the
  call at about 25 000 bit/s.

A V.ARC call starts with V.8. Each modem puts a block in the non-standard
facilities category of its CM or JM. If the two modems have the block,
they do the V.ARC handshake (300 bit/s DBPSK) and then the V.ARC mode. If
the far modem does not have the block, the call continues as a usual V.8
call.

This page is a summary. The full wire format is in
[the technical details](varc-spec-details.md). That document is D-Modem's
own description of the protocol. We wrote it from the BinModem design
notes and from the behaviour of BinModem 6.3.1. It does not contain
BinModem code.

## Status

`AT+MS=VARC` selects V.ARC in D-Modem. `AT+MS=VARCP` selects V.ARC set
to PCM, and `AT+MS=VARCQ` V.ARC set to QAM. Refer to
[V.ARC in D-Modem](dsp/varc.md).

| Part | Specified | In D-Modem |
|---|---|---|
| The V.ARC block in V.8 | Yes | Yes |
| The V.ARC handshake | Yes | Yes |
| The framing layer and the link layer | Yes | Yes |
| V.ARC/G.711 | Yes | Yes |
| V.ARC/L16 | Yes | Yes |
| V.ARC/DMT | Yes | Yes, at 8000 Hz and on wideband lines |
| V.ARC/PCM locked to G.711 | Yes | Yes |
| V.ARC/PCM and V.ARC/QAM as waveforms | Yes | Yes, at 8000 Hz and on wideband lines |
| The low-density code of V.ARC/QAM | Yes | Yes (the transmitter) |
| Compression of the stream (LZ, V.44, V.42bis) | Yes | Yes |
| The V.ARC block in V.8 bis | Yes | Yes |

## Versions

BinModem changes the wire format of V.ARC between releases. For example,
a BinModem before 5.6.0 uses a different handshake. The technical details
apply to BinModem 6.3.1. If a BinModem release changes the wire format,
we will update the technical details and the interop tests.
