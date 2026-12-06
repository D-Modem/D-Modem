# V.ARC in D-Modem

V.ARC is the wideband mode of BinModem, a softmodem of another project.
D-Modem has three V.ARC modes:

- V.ARC/G.711, its mode for a G.711 call. In this mode the codewords of
  the call are the data. Thus, a D-Modem can connect to a BinModem, or to
  a D-Modem, at 48640 to 60928 bit/s in each direction.
- V.ARC/DMT at 8000 Hz, the multicarrier mode. It continues the call when
  the path changes the codewords, at about 22000 to 26000 bit/s in each
  direction.
- V.ARC/PCM locked to G.711. Each sample is one codeword of the codec.
  The receiver learns what each codeword of the far modem arrives as, and
  selects the codewords that it can tell apart: up to 53312 bit/s in each
  direction.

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
- If the path changes the codewords (for example, a digital pad or a
  transcoder), V.ARC/G.711 finds no sync word in 4 s, or does not load the
  channel in 10 s. Then the call continues as V.ARC/DMT. The `CONNECT`
  comes when each modem sends with a table that the other modem measured:
  usually 15 to 25 s after the handshake. If the channel is not loaded in
  40 s, the call stops with `NO CARRIER`.
- If the handshake selects V.ARC/DMT (for example, the far modem is not on
  a G.711 call), the call starts as V.ARC/DMT.
- If the far modem does not have V.ARC, V.8 continues as usual, for
  example with V.34.

Send `AT+MS=VARCP` to ask for V.ARC/PCM. If the two modems ask for it on
G.711 lines at 8000 Hz, the handshake selects V.ARC/PCM locked to G.711.
The two laws can be different. The `CONNECT` shows 41024 when each modem
uses the set of codewords that the other modem selected. After 5 s with
no lost packets, the rate goes to 53312 bit/s. A path that makes some
codewords arrive the same (for example, a robbed bit) gives a smaller set.
`AT+MS=VARCQ` asks for V.ARC/QAM, which D-Modem does not have yet.

The link layer of V.ARC corrects the errors. Thus, the modem does not
use LAPM or MNP on a V.ARC call.

## The code

| File | Contents |
|---|---|
| `dsp/varc.h`, `dsp/varc.cpp` | The V.8 block, the capabilities and the agreement, the framing layer, the link layer (the `Station` of any mode) and V.ARC/G.711 |
| `dsp/varc_map.h` | The points: the Gray-coded ladders and the QAM grids, and the order of the bits |
| `dsp/varc_dmt.h`, `dsp/varc_dmt.cpp` | V.ARC/DMT: the plan, the transmitter and D-Modem's receiver |
| `dsp/varc_locked.h`, `dsp/varc_locked.cpp` | V.ARC/PCM locked to G.711: the sync word, the starting table, the transmitter, and the receiver that learns the codewords and selects the set |
| `dsp/varc_hello.h`, `dsp/varc_hello.cpp` | The handshake: the DBPSK transmitter and receiver, and the CL, MS and ACK transaction |
| `dsp/dp_varc.cpp` | The pump (`DP_VARC` 152, `DP_VARCQ` 153, `DP_VARCP` 154; the id gives the modulation that the modem asks for): the quiet time after V.8, the handshake, then V.ARC/G.711, V.ARC/DMT or V.ARC/PCM locked. It moves start-stop characters between the core and the link layer |
| `dsp/dp_v34.cpp` | V.8: the block in CM and JM, and the selection of V.ARC before V.34 |

The V.ARC/DMT receiver is D-Modem's own. It finds the symbols by the
match of each guard with the end of its body, and the superframe by a
sync symbol. It puts the window a third of a guard into the symbol, by
the slope of the phase of the channel. It adds the copies of each point
of the starting table with a weight for each carrier, and it measures the
noise of each carrier over 64 symbols. It ignores the quarter of the
symbols with the most noise, because the far modem can start again during
the measurement. It asks for a higher table when the line stays better
for four superframes.

The handshake receiver does not recover the symbol clock. It reads the
bits at eight phases of the symbol at the same time, and each phase has its
own HDLC receiver. The handshake repeats its messages, so one phase that
reads a frame is sufficient.

## Limits

- D-Modem does not have V.ARC/PCM or V.ARC/QAM as waveforms yet. If the
  handshake selects one of these modes, the call stops with `NO CARRIER`.
  If V.ARC/PCM locked does not load the channel (no sync word in 4 s, or
  not loaded in 10 s), the call also stops: BinModem then continues with
  the PCM waveform.
- V.ARC/DMT runs at 8000 Hz only. D-Modem does not have the wideband
  rates of a sound card.
- D-Modem does not have the LZ compression of V.ARC. It does not send
  SQUEEZE frames. Thus, the far modem sends the stream without
  compression.
- D-Modem does not put the V.ARC block in V.8 bis.

## Tests

- `dsp/test/varc_test.cpp` checks the examples of the technical details,
  the framing layer, the link layer, the points, two V.ARC/G.711 ends back
  to back with lost packets, two V.ARC/DMT ends back to back through
  mu-law with a delay, two V.ARC/PCM locked ends back to back (one law,
  two laws, and a robbed bit with lost packets), and two handshakes back
  to back.
- The interop tests `open_varc` and `open_varc_alaw` make D-Modem to
  D-Modem calls through netsim. `open_varc_dmt` puts a 6 dB pad on the
  path, so the call continues as V.ARC/DMT. `open_varcp`,
  `open_varcp_alaw` and `open_varcp_pad` make V.ARC/PCM locked calls.
- `dsp/test/varc_binmodem.py` makes a call between D-Modem (`half_open8`)
  and BinModem. The `varc_binmodem_*` tests run it in each law and in each
  direction. They need `binmodem-pipe`, a small program that runs
  BinModem 6.3.1 on a G.711 line. The `varc_binmodem_dmt_*` tests make
  V.ARC/DMT calls: through a 6 dB pad, or with BinModem told that its
  line is not a G.711 call. The `varc_binmodem_pcm_*` tests make V.ARC/PCM
  locked calls (`--ms VARCP`). `binmodem-pipe` links BinModem, which is GPL-3.0, so
  it is not part of D-Modem. Give its path in the CMake variable
  `DMODEM_BINMODEM_PIPE`. Without it, the tests are skipped.
