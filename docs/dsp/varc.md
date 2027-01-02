# V.ARC in D-Modem

V.ARC is the wideband mode of BinModem, a softmodem of another project.
D-Modem has five V.ARC modes:

- V.ARC/G.711, its mode for a G.711 call. In this mode the codewords of
  the call are the data. Thus, a D-Modem can connect to a BinModem, or to
  a D-Modem, at 48640 to 60928 bit/s in each direction.
- V.ARC/DMT, the multicarrier mode. At 8000 Hz it continues the call when
  the path changes the codewords, at about 22000 to 26000 bit/s in each
  direction. On a wideband line it sends about 274 000 bit/s at
  48000 Hz and about 549 000 bit/s at 96000 Hz in each direction.
- V.ARC/PCM locked to G.711. Each sample is one codeword of the codec.
  The receiver learns what each codeword of the far modem arrives as, and
  selects the codewords that it can tell apart: up to 53312 bit/s in each
  direction.
- V.ARC/QAM, one carrier, at a third of the sample rate in baud. At
  8000 Hz it is 2667 baud (or 3700 baud with a fit), at about 27000 to
  37000 bit/s in each direction with the trellis code. At 48000 Hz it is
  16000 baud, at about 283 000 bit/s with the low-density code. With the
  wide fit that the probe of the band selects, it is 19 200 baud, at
  about 318 000 to 344 000 bit/s.
- V.ARC/PCM as a waveform, levels on one axis at two thirds of the
  sample rate in baud. At 8000 Hz it is 5333 baud, at about 20000 to
  22500 bit/s in each direction. At 48000 Hz it is 32000 baud, at about
  242 000 bit/s.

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
- The path can change the codewords, for example with a digital pad or
  a transcoder. Then V.ARC/G.711 finds no sync word in 4 s, or does not
  load the channel in 10 s. Then the call continues as V.ARC/DMT. The
  `CONNECT` comes when each modem sends with a table that the other
  modem measured: usually 15 to 25 s after the handshake. If the channel
  is not loaded in 40 s, the call stops with `NO CARRIER`.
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
If the path does not carry the codewords (no sync word in 4 s, or not
loaded in 10 s), the call continues as V.ARC/PCM, the waveform.

Send `AT+MS=VARCQ` to ask for V.ARC/QAM. On a line of 16 000 Hz or
less, each modem measures the probe tones of the far modem in the
handshake. It asks for the widest fit that the line passes. A G.711 call
with no filter gives fit 1: 3700 baud at 8000 Hz, about 35 600 bit/s
each way between two D-Modems (with the carrier as built, 2667 baud).

Send `AT+VARC=<baud>,<code>,<bits>` to set what the far modem sends
with in V.ARC/QAM or V.ARC/PCM. The values are the baud (the nearest
speed that the mode has), the percentage of each codeword that is data,
and the bits of each symbol. 0 lets the modem select the value. For
example, `AT+VARC=8000,50,4` at 48000 Hz gives 8000 baud, 16 points and
a code of one half: about 15 500 bit/s. If the two modems ask for
different modulations, the handshake selects the multicarrier
modulation.

On a SIP call in L16 (16-bit linear samples, RFC 3551), the two modems
say so in the handshake, and the call is V.ARC/L16. The samples are the
data, at about 100 000 bit/s each way. With the light code after 5 s
with no lost packets, it is about 124 000 bit/s. To make dmodemd offer
L16 first, set `SIP_L16=yes` (refer to [Using dmodemd](../usage.md)). If
the far modem is not on an L16 line, the handshake selects V.ARC/DMT. If
the path changes the samples, V.ARC/L16 finds no sync word in 4 s, and
the call continues as V.ARC/DMT.

With V.8 bis (`AT+A8E=1,1,,1`), the CL of D-Modem has the V.ARC block
(section 3.4 of the technical details). If the CL of the far modem has
the block, the MS of the caller selects V.ARC, and V.8 follows. To offer
V.ARC when `+MS` gives a different modulation, send `AT+VARCBIS=<mode>`:
1 multicarrier, 2 QAM, 3 PCM (0, the default, does not offer it). Then
the V.8 bis CL and the V.8 menus have the V.ARC block too. If the far
modem has V.ARC, the call is a V.ARC call. If not, the call uses the
modulation of `+MS`. The second value of `+VARCBIS` (wires), and
`AT+MS=VARC2W` (`VARCQ2W`, `VARCP2W`), set the bit of one pair of wires
in the V.8 block. The agreement does not use the bit.

On a wideband line (a sound card or the WB stick at 48000, 96000 or
192000 Hz), set the line to a leased line and send `AT&L1+MS=VARC` (or
`VARCQ`, `VARCP`). Then dial with `ATD`, and answer with `ATA` or
`S0=1`. As BinModem does on a sound card, the modem first does call
progress and V.8 at 8000 Hz. It uses the mean of each group of samples
(6 at 48000 Hz), and sends each of its samples that number of times.
After V.8, the V.ARC handshake tells the line's rate to the far modem.
The call is V.ARC/DMT, V.ARC/QAM or V.ARC/PCM as a waveform at the
line's rate. The line's rate must be a whole number of times 8000 Hz.
If the two ends have different rates, each direction runs at the lower
rate, and the faster end converts (16 times at most). An example is a
card at 96000 Hz and a card at 48000 Hz. On a card with two channels,
the program gives the samples to `dmodem_process_frames()`: the modem
hears the mean of the channels and sends its signal on each, as BinModem
does.

The clocks of two sound cards are different by some 50 parts in a
million. D-Modem's receiver reads the line at the rate of the far clock
(`varc::Clocked`). A loop on the timing of each sync finds it in a few
seconds. The receiver measures the line for its first table after that.
After that, QAM and PCM give the loop the delay of the equaliser, and
the loop moves the time slowly, so that the equaliser can follow it.

After the handshake, two sound cards probe the whole band of the line
(section 4.8 of the technical details, `varc::Survey` in
`dsp/varc_survey.cpp`). Each modem sends a comb of tones, and listens
for the comb of the far modem: 1 s when it hears it, 2 s when it does
not. For V.ARC/QAM, each modem then tells the fit that it wants to hear:
the one that carries most by the probe. On a good line this is wide fit
1 (19 200 baud at 48000 Hz) in each direction. V.ARC/QAM at 48000 Hz
then carries about 340 000 bit/s from D-Modem to BinModem and 318 000
bit/s back. With the carrier as built, it carries about 285 000 bit/s
each way. Between two D-Modems, it carries about 344 000 bit/s each way.

When the agreement sets the two-wires bit, the two modems then take
turns on the line before the mode starts (`varc::Turns` in
`dsp/varc_hello.cpp`). Each modem sends 6 dB down. Each modem learns
its echo in its own turn (`varc::Echo` in `dsp/varc_echo.cpp`) and
cancels it from then on. On a test line with an echo as loud as the far
end, the echo is 45 dB down. V.ARC/DMT then carries about 185 000 bit/s
each way at 48000 Hz. A modem that hears no echo goes back to its full
level. If no table is loaded in either direction for 25 s after the
turns, the modem sends AGAIN. The probe and the turns take about 6 s
between two D-Modems. Against BinModem, the call is loaded about 7 to 11
s after the handshake (before: about 10 to 17 s).

The link layer of V.ARC corrects the errors. Thus, the modem does not
use LAPM or MNP on a V.ARC call. A block of a fast mode can hold many
kilobytes. The pump gives the stream to the DTE at not more than twice
the receiving rate, so that the buffer of the DTE does not overflow.

## The code

| File | Contents |
|---|---|
| `dsp/varc.h`, `dsp/varc.cpp` | The V.8 block, the capabilities and the agreement, the framing layer, the link layer (the `Station` of any mode), V.ARC/G.711 and V.ARC/L16 |
| `dsp/varc_map.h` | The points: the Gray-coded ladders and the QAM grids, and the order of the bits |
| `dsp/varc_dmt.h`, `dsp/varc_dmt.cpp` | V.ARC/DMT: the plan, the transmitter and D-Modem's receiver |
| `dsp/varc_locked.h`, `dsp/varc_locked.cpp` | V.ARC/PCM locked to G.711: the sync word, the starting table, the transmitter, and the receiver that learns the codewords and selects the set |
| `dsp/varc_sc.h`, `dsp/varc_sc.cpp` | V.ARC/QAM and V.ARC/PCM as waveforms: the shape, the sync word, the transmitter and D-Modem's receiver |
| `dsp/varc_trellis.h`, `dsp/varc_trellis.cpp` | The trellis code and the shell mapper of V.ARC/QAM: the encoder, and the Viterbi decoder of the receiver |
| `dsp/varc_ldpc.h`, `dsp/varc_ldpc.cpp` | The low-density parity-check code of V.ARC/QAM on a wide line and its grid of cells: the encoder, and the layered min-sum decoder of the receiver |
| `dsp/varc_pace.h`, `dsp/varc_pace.cpp` | A mode at another rate: twice as fast (V.ARC/PCM), slower, or resampled (a fit) |
| `dsp/varc_lz.h`, `dsp/varc_lz.cpp` | The LZ of V.ARC: matches against 256 KiB of history and a range coder |
| `dsp/varc_squeeze.h`, `dsp/varc_squeeze.cpp` | The compression of the stream and the SQUEEZE frames that agree on it |
| `dsp/varc_survey.h`, `dsp/varc_survey.cpp` | The probe of the whole band of a line between two sound cards, and the choice of a fit after it |
| `dsp/varc_echo.h`, `dsp/varc_echo.cpp` | The echo canceller on one pair of wires: the delay by one FFT, and a filter of 4 ms fitted by least squares |
| `core/varcz.h`, `core/varcz.cpp` | The core's V.42bis and V.44 for the stream (`MDMPRM_VARCZ`) |
| `dsp/varc_hello.h`, `dsp/varc_hello.cpp` | The handshake: the DBPSK transmitter and receiver, and the CL, MS and ACK transaction |
| `dsp/dp_varc.cpp` | The pump (`DP_VARC` 152, `DP_VARCQ` 153, `DP_VARCP` 154; the id gives the modulation that the modem asks for): the quiet time after V.8, the handshake, then V.ARC/G.711, V.ARC/DMT, V.ARC/PCM locked, V.ARC/QAM or V.ARC/PCM as a waveform. It moves start-stop characters between the core and the link layer |
| `dsp/dp_v34.cpp` | V.8: the block in CM and JM, and the selection of V.ARC before V.34 |
| `dsp/v8bis.h`, `dsp/v8bis.cpp`, `dsp/dp_v8bis.cpp` | V.8 bis: the block in the CL and the MS (`add_varc()`, `varc_of()`), and the MS that selects V.ARC |
| `core/modem.cpp` | `+VARCBIS` and `+MS`: the V.ARC mode to offer (`MDMPRM_VARC_OFFER`) |
| `core/interface.cpp` | The DTE's characters that wait for the line (`MDMPRM_DTE_WAITING`) |

The V.ARC/DMT receiver is D-Modem's own. It finds the symbols by the
match of each guard with the end of its body, and the superframe by a
sync symbol. It puts the window a third of a guard into the symbol, by
the slope of the phase of the channel. It adds the copies of each point
of the starting table with a weight for each carrier, and it measures the
noise of each carrier over 64 symbols. It ignores the quarter of the
symbols with the most noise, because the far modem can start again during
the measurement. It asks for a higher table when the line stays better
for four superframes.

The V.ARC/QAM and V.ARC/PCM receiver is also D-Modem's own. It finds the
sync word by correlation, and starts its equaliser (8 symbols each side,
three taps a symbol) from the gain of the word. It sets the gain and the
phase of the equaliser again from each sync word, because the far modem
can change its level. It measures the noise over 4000 symbols, and asks
for the table that carries the most. A table uses a plain grid with the
`P` of a code of section 6.9, the trellis code (64 states, decoded with
Viterbi), or the low-density code.

The handshake receiver does not recover the symbol clock. It reads the
bits at eight phases of the symbol at the same time, and each phase has its
own HDLC receiver. The handshake repeats its messages, so one phase that
reads a frame is sufficient.

## Compression

The link layer compresses the stream (`dsp/varc_squeeze.cpp`, section
12 of the technical details). The two modems agree on the method with
SQUEEZE frames. Each direction uses the best method that the two modems
have: LZ (`dsp/varc_lz.cpp`), then V.44, then V.42bis. The core gives
V.42bis and V.44 through `MDMPRM_VARCZ` (`core/varcz.cpp`, with the
coders of `link/`). `AT+VARCZ` selects the methods: 0 none, 1 V.42bis
and V.44 as `%C`, `+DS` and `+DS44` allow them, 2 also LZ (the
default). Without the core, the pump has LZ only.

The pump gives all the characters that the DTE has at one time to the
link layer as one write. Each write is one block of the method, which
the far modem can read when it arrives. The log tells the methods in
use: `varc: compression LZ out, LZ in`. If the far stream does not
decode, the pump ends the call.

## SLOWED and AGAIN

In V.ARC/DMT, V.ARC/QAM and V.ARC/PCM as a waveform, the pump keeps the
handshake's carrier (`varc::Watch` in `dsp/varc_hello.cpp`, section 4.7
of the technical details):

- If the receiver reads no codeword of the far modem for `15 + 3 × k`
  seconds, it changes to the next slower speed and sends SLOWED.
- When SLOWED arrives, the transmitter changes to that speed.
- `ATO1` (or V.80's `<EM><rtn>`) sends AGAIN. Then both modems train
  again on the same link. When AGAIN arrives, the pump trains again.

While the carrier sends a message, the transmitter of the mode waits.

## CPU time

`dmodem_bench` has four V.ARC cases (refer to [the CPU benchmark](../benchmark.md)).
This table gives the CPU time of the data mode, for the two modems
together, on one core of the build machine:

| Case | Rate each way | CPU for each second of the line |
|---|---|---|
| `varc_g711` | 48 640 bit/s | 8 ms |
| `varc_dmt48` | 419 000 bit/s | 50 ms |
| `varc_qam48` | 290 000 to 400 000 bit/s (wide fit 1) | 137 ms |
| `varc_pcm48` | 211 000 to 306 000 bit/s | 83 ms |

These figures include the loop on the far clock (`varc::Clocked`, 128
taps for each sample). Its window and the window of the resampler of a
fit are one block of memory. The matched filter and the pulse filter
add two sums at once. Thus, V.ARC/QAM costs less than before the loop
(180 ms).

V.ARC/QAM with a wide fit costs about three times the carrier as built
(63 ms at 310 000 bit/s). Its pulse is 137 symbols each side. Its
matched filter is moved by a part of a sample, and thus uses each tap
one time. Also, two resamplers run. The longer equaliser (97 taps) gives
V.ARC/PCM about 25% more rate for about 15% more CPU time.

The receiver of the handshake carrier (`HelloEar`) listens during each
modulated mode (section 4.7 of the specification). Above 8000 Hz, it
adds each group of samples into one sample at 8000 Hz, then it filters.
Before, its filter had 961 taps at 48000 Hz, and it used 44% to 74% of
the CPU time of the data mode.

The larger costs now are these:

- V.ARC/QAM and V.ARC/PCM: the matched filter and the equalizer of
  `ScRx`, and the pulse filter of `ScTx`. V.ARC/PCM also runs at twice
  the line rate inside (`Twice`, `Half`). The pulse is the same on each
  side of its middle, thus the matched filter uses each tap for two
  samples. `Varc.ScPulseEven` checks this. The equalizer reads its
  samples one time for the filter and for the update.
- V.ARC/DMT: the FFT, the LZ compression, and the start-stop framing of
  the characters between the core and the pump. Most of the cost of LZ
  is its range coder. The bench data does not compress, thus each octet
  is a literal. The match search skips a candidate that differs at the
  length of the best match so far.

The receiver decodes a block of the low-density code in steps, not in
one frame (issue 388). When the block arrives, the receiver does five
turns of the decoder at once. Most blocks meet their checks in these
turns. If a block does not, the receiver does one step (the rows of one
turn) every 24 samples. Thus, a full decode ends before the next block
arrives. The link layer gets a block only when its decode is complete.
If more than two decodes wait, the receiver completes the oldest at once.

The loop on the far clock and the resampler share their tables of
taps. The first loop calculates the table, and each loop after it uses
the same table. The FFT (`VwbFft`) does two butterflies at a time. The
results are the same, bit for bit.

The core tells the pump how many characters of the DTE wait
(`MDMPRM_DTE_WAITING`). The pump then takes the bits of all of them in
one call. A core that does not know returns -1, and the pump takes one
character at a time.

## Limits

- D-Modem's receiver asks for the low-density parity-check code of
  V.ARC/QAM when the line is good for 13 bits a symbol or more. This
  occurs on a wide line with a high SNR, not on a G.711 line.
- D-Modem uses the probe of the whole band only to select a fit of
  V.ARC/QAM. Its other modes do not use it.
- D-Modem's echo canceller learns the echo only in its turn. An echo
  that moves later is not followed.

## Tests

- `dsp/test/varc_test.cpp` checks these items:
  - the examples of the technical details, the framing layer, the link
    layer and the points
  - two V.ARC/G.711 ends back to back with lost packets
  - two V.ARC/DMT ends back to back through mu-law with a delay
  - two V.ARC/PCM locked ends back to back (one law, two laws, and a
    robbed bit with lost packets)
  - two V.ARC/QAM ends (as built, and with fit 1), and two V.ARC/PCM
    waveform ends back to back through mu-law
  - two handshakes back to back.

  It also checks LZ against the example of the technical details and on
  a long stream. It checks the agreement of the compression with lost
  SQUEEZE frames, and with no common method. It also checks it with the
  one lost frame that tells a modem that the far modem knows its method,
  and with a far modem that has none. `Varc.SurveyBackToBack` checks
  the probe of the whole band. Two ends on one line hear the far comb
  and the far choice. An end with no far comb stops after 2 s.
  `Varc.TurnsOnePair` and `Varc.TurnsNoCaller` check the turns on one
  pair of wires: two ends on one line, and an answerer that hears no
  turn of the caller. `Varc.ProbeFit` checks the fit that the probe
  tones give on lines of different bands.
- The interop tests `open_varc` and `open_varc_alaw` make D-Modem to
  D-Modem calls through netsim. `open_varc_dmt` puts a 6 dB pad on the
  path, so the call continues as V.ARC/DMT. `open_varcp`,
  `open_varcp_alaw` and `open_varcp_pad` make V.ARC/PCM locked calls.
  `open_varcq` makes a V.ARC/QAM call (fit 1 from the probe tones).
  `open_varcq_asked` makes one with `+VARC=1333,50,4`, and
  `open_varcq_2w` one with `+MS=VARCQ2W`. `open_varcp_wave` makes a
  V.ARC/PCM waveform call. `DSP_VARC_LINE=wave` tells the far end that
  the line carries a waveform. `open_varc` checks that the two ends use
  LZ. `open_varc_v44`, `open_varc_v42bis` and `open_varc_plain` check
  V.44, V.42bis and no compression.
- The interop tests `open_varc_bis` and `open_varcq_v8bis` start the
  call with V.8 bis: the MS selects V.ARC, and V.8 agrees on it.
  `open_varc_bis_one` has `+VARCBIS` at one end only, so the call is
  V.34. `dsp/test/v8bis_test.cpp` checks the V.ARC block of a CL and of
  an MS against BinModem's octets.
- `Varc.TrellisDecode` checks the frame numbers of the shell mapper in
  reverse, and blocks through the Viterbi decoder, clean and through
  noise 4.5 dB above the limit.
- `Varc.LdpcCode` checks the check matrix (three squares in each data
  column, no loop of four), the codewords, and the decoder through noise.
  It also decodes each word in steps, and the word must be the same.
  `Varc.LdpcCells` checks the shell mapper of the grid, the power and a
  block through the grid and back. `Varc.QamLdpcReceiver` sends
  V.ARC/QAM at 48000 Hz through noise 50 dB down. The receiver must ask
  for the low-density code and read each block of it.
- `Varc.L16Sync` and `Varc.L16Stations` check the sync word of 7.6 and
  two V.ARC/L16 ends back to back with lost packets. The interop test
  `open_varc_l16` makes an L16 call through netsim (`NET=...:l16`), and
  `open_varc_l16_one` has L16 at one end only (V.ARC/DMT). The dmodemd
  test `dmodemd_l16` checks the SDP and the RTP of L16.
- `dsp/test/varc_wide_test.cpp` makes calls between two D-Modems on a
  leased line with a delay and noise, with 300 kB or 600 kB each way. At
  48000 Hz the calls are V.ARC/DMT, V.ARC/QAM and V.ARC/PCM as a
  waveform. At 96000 Hz the call is V.ARC/DMT. The `Clock` tests put the
  two clocks 50 parts in a million apart. The `Echo` tests give each end
  an echo as loud as the far end. `Dmt48000Stereo` puts the caller on a
  card with two channels. The `96000To48000` tests have a card at each
  rate. `UnloadedAgain` cuts one direction (AGAIN after 25 s), and
  `AskedByHand` sets `+VARC=8000,50,4`. Built with
  `VARC_WIDE_BINMODEM`, it is `varc_wide_binmodem_test`: calls between
  D-Modem and BinModem on a sound card at 48000 Hz. The calls are
  V.ARC/DMT, V.ARC/QAM with the low-density code, and V.ARC/PCM as a
  waveform, with each modem as the caller. It needs `binmodem-pipe` with
  `--rate 48000`.
- `dsp/test/varc_binmodem.py` makes a call between D-Modem (`half_open8`)
  and BinModem. The `varc_binmodem_*` tests run it in each law and in each
  direction. They need `binmodem-pipe`, a small program that runs
  BinModem 6.3.1 on a G.711 line. The `varc_binmodem_dmt_*` tests make
  V.ARC/DMT calls: through a 6 dB pad, or with BinModem told that its
  line is not a G.711 call. The `varc_binmodem_pcm_*` tests make V.ARC/PCM
  locked calls (`--ms VARCP`). The `varc_binmodem_qam_*` tests make
  V.ARC/QAM calls, where BinModem asks for fit 1 and the trellis code.
  The `varc_binmodem_pcmwave_*` tests make V.ARC/PCM waveform calls.
  The `varc_binmodem_lz_*`, `varc_binmodem_v44_*` and
  `varc_binmodem_v42bis_*` tests check that each method of compression
  works in the two directions. `varc_binmodem_slowed_mulaw_call` and
  `varc_binmodem_slows_alaw_answer` put a low-pass filter on one
  direction, so that one modem asks the other for a slower speed.
  `varc_binmodem_again_mulaw_answer` makes BinModem ask for a retrain.
  `varc_binmodem_v8bis_mulaw_call` starts with V.8 bis: BinModem's CL
  has the V.ARC block and D-Modem's MS selects V.ARC.
  `varc_binmodem_varcbis_alaw_answer` sets the two modems to V.34 with
  `+VARCBIS=2`, so V.8 agrees on V.ARC. `varc_binmodem_l16_*` make
  V.ARC/L16 calls on a line of linear samples (`--law l16`).
  `binmodem-pipe` links BinModem, which is GPL-3.0, so
  it is not part of D-Modem. Give its path in the CMake variable
  `DMODEM_BINMODEM_PIPE`. Without it, the tests are skipped.
