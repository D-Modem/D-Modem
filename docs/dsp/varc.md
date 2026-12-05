# V.ARC in D-Modem

V.ARC is the wideband mode of BinModem, a softmodem of another project.
D-Modem has V.ARC/G.711, its mode for a G.711 call. In this mode the
codewords of the call are the data. Thus, a D-Modem can connect to a
BinModem, or to a D-Modem, at 48640 to 60928 bit/s in each direction.

[V.ARC](../varc-spec.md) gives the protocol, and
[its technical details](../varc-spec-details.md) give the wire format.
This page tells how D-Modem uses it.

## How to use it

Send `AT+MS=VARC`, then dial or answer. The line must be G.711 at 8000 Hz
from end to end, with no transcoding (for example, a SIP call in PCMU or
PCMA). The modem puts the V.ARC block in its V.8 menu together with its
usual modulations:

- If the far modem has V.ARC, the two modems do the V.ARC handshake and
  connect with V.ARC/G.711. The `CONNECT` shows 48640. After 5 s with no
  lost packets, the rate goes to 56832 bit/s (mu-law) or 60928 bit/s
  (A-law).
- If the far modem does not have V.ARC, V.8 continues as usual, for
  example with V.34.

The link layer of V.ARC corrects the errors. Thus, the modem does not
use LAPM or MNP on a V.ARC call.

## The code

| File | Contents |
|---|---|
| `dsp/varc.h`, `dsp/varc.cpp` | The V.8 block, the capabilities and the agreement, the framing layer, the link layer and V.ARC/G.711 |
| `dsp/varc_hello.h`, `dsp/varc_hello.cpp` | The handshake: the DBPSK transmitter and receiver, and the CL, MS and ACK transaction |
| `dsp/dp_varc.cpp` | The pump (`DP_VARC`, 152): the quiet time after V.8, the handshake, then V.ARC/G.711. It moves start-stop characters between the core and the link layer |
| `dsp/dp_v34.cpp` | V.8: the block in CM and JM, and the selection of V.ARC before V.34 |

The handshake receiver does not recover the symbol clock. It reads the
bits at eight phases of the symbol at the same time, and each phase has its
own HDLC receiver. The handshake repeats its messages, so one phase that
reads a frame is sufficient.

## Limits

- D-Modem does not have V.ARC/PCM, V.ARC/QAM or V.ARC/DMT. If the
  handshake selects one of these modes, or if the path changes the
  codewords, the call stops with `NO CARRIER`. BinModem would continue
  with V.ARC/DMT in that case.
- D-Modem does not have the LZ compression of V.ARC. It does not send
  SQUEEZE frames. Thus, the far modem sends the stream without
  compression.
- D-Modem does not put the V.ARC block in V.8 bis.

## Tests

- `dsp/test/varc_test.cpp` checks the examples of the technical details,
  the framing layer, the link layer, two V.ARC/G.711 ends back to back
  with lost packets, and two handshakes back to back.
- The interop tests `open_varc` and `open_varc_alaw` make D-Modem to
  D-Modem calls through netsim.
- `dsp/test/varc_binmodem.py` makes a call between D-Modem (`half_open8`)
  and BinModem. The `varc_binmodem_*` tests run it in each law and in each
  direction. They need `binmodem-pipe`, a small program that runs
  BinModem 6.3.1 on a G.711 line. It links BinModem, which is GPL-3.0, so
  it is not part of D-Modem. Give its path in the CMake variable
  `DMODEM_BINMODEM_PIPE`. Without it, the tests are skipped.
