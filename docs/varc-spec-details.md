# V.ARC: technical details

This document gives the wire format of V.ARC. V.ARC is the wideband mode of
BinModem (<https://github.com/CasualArclamp/BinModem>). For a summary, refer
to [V.ARC: the wideband mode of BinModem](varc-spec.md).

We wrote this document from the BinModem design notes
(`docs/design/v-arc.md` in BinModem) and from the behaviour of BinModem 6.3.1.
It is D-Modem's own description. It does not contain BinModem code. Where
this document and BinModem 6.3.1 do not agree, BinModem 6.3.1 is correct,
and this document has an error.

This edition specifies these parts:

- The V.ARC block in V.8 and in V.8 bis (section 3).
- The V.ARC handshake (section 4).
- The framing layer (section 5).
- The link layer (section 6).
- The two direct modes: V.ARC/G.711 and V.ARC/L16 (section 7).
- V.ARC/DMT, the multicarrier mode (section 9).
- V.ARC/PCM locked to G.711 (section 10).
- V.ARC/QAM and V.ARC/PCM as waveforms (section 11), with the
  low-density parity-check code of V.ARC/QAM on wide lines (section
  11.10).
- The compression of the stream (section 12).

## 1. Conventions

- "Shall" gives a requirement. "Should" gives a recommendation. "May" gives
  a permission.
- An octet is sent least significant bit first, unless this document says
  a different order.
- A multi-octet number is little-endian: the least significant octet is
  first.
- `0x` gives a hexadecimal number.
- A level is a sample value. Full scale is 1.0. For G.711, 1.0 is the
  linear value 32768 (refer to section 7.1).
- The "caller" is the modem that sent CM in V.8. The "answerer" is the
  modem that sent JM in V.8.

## 2. The sequence of a call

| Step | What occurs | Section |
|---|---|---|
| 0 | Optional: V.8 bis. Each modem can say in its CL that it has V.ARC | 3.4 |
| 1 | V.8: ANSam, CM, JM, CJ. Each modem says in its menu that it has V.ARC | 3 |
| 2 | Each modem keeps the line quiet for 0.4 s | 3.3 |
| 3 | The V.ARC handshake: CL, MS, ACK | 4 |
| 4 | The mode that the handshake selected | 7, 9 |

If one menu does not have the V.ARC block, the call continues as the mode
that V.8 selected. Step 2 and the steps after it do not occur.

## 3. The V.ARC block in V.8

### 3.1 The block

The V.ARC block goes in the non-standard facilities category of V.8
(tag `1111`, Table 8/V.8). The block has 10 octets:

| Octet | Value | Meaning |
|---|---|---|
| 0 | `0x09` | The length of the remainder of the block: 9 octets |
| 1, 2 | `0xFF 0xFF` | The T.35 country code. `0xFF` in the first octet tells that a second octet follows |
| 3 | `0x04` | The length of the provider code |
| 4 to 7 | `0x42 0x69 0x6E 0x4D` | The provider code: "BinM" in ASCII |
| 8 | `0x01` | The edition of the block |
| 9 | flags | Refer to the table that follows |

The flags octet:

| Bits | Meaning |
|---|---|
| 0 and 1 | The modulation that the modem was set to: 0 multicarrier (`VARC`), 1 QAM (`VARCQ`), 2 PCM (`VARCP`) |
| 2 | 1: the modem was set to one pair of wires (`VARC2W` and the other `2W` modes). The handshake does not use this bit |
| 3 to 7 | 0 |

Note: the country code and the provider code are not registered. BinModem
selected them.

### 3.2 How the block goes in a V.8 menu

1. Send the category octet `0x0F` after the standard categories of the
   menu.
2. Divide the 80 bits of the block into groups of five bits. Take the bits
   in order: octet 0 first, and in each octet bit 0 first.
3. Send one extension octet for each group (16 octets). Put the five bits
   of the group in bits 0, 1, 2, 6 and 7 of the extension octet, in that
   order. Set bits 3, 4 and 5 to `010`. That is, OR the bits with `0x10`.

The category and the extension octets of the block are:

```
0F 51 D0 D7 D7 57 12 50 50 51 93 D3 D2 94 10 10 10
```

This is the block with flags `0x00`. D-Modem's V.cvm field (refer to
[the V.cvm proposal](vcvm-spec-details.md)) uses the same method.

A receiver shall find the block as follows:

1. Collect the extension octets that follow a `0x0F` category octet.
2. Make the octets of the field from the five bits of each extension
   octet, in the order above.
3. Read the blocks of the field. Each block starts with its length octet.
   Skip a block that does not have the country code `0xFF 0xFF` and the
   provider code "BinM".
4. If octet 8 of the block is not `0x01`, ignore the block.

A modem that does not know the block ignores it (clause 5/V.8).

### 3.3 Rules

- The caller puts the block in its CM if it was set to a V.ARC mode.
- The answerer puts the block in its JM only if the CM had the block and
  the answerer was set to a V.ARC mode.
- The menu also offers the usual modulations of the modem. Thus, the two
  modems agree on a usual mode in the same exchange, if one of them does
  not have V.ARC.
- When V.8 is complete and both menus had the block, each modem keeps the
  line quiet for 0.4 s. Then the V.ARC handshake starts. V.8 is complete
  for the caller when it sent CJ. V.8 is complete for the answerer when it
  received CJ.
- The modulation in the flags of the block does not select the mode. The
  handshake selects the mode.
- On a line faster than 8000 Hz (a sound card), V.8 operates at 8000 Hz
  on the samples of the line. If the line has `k` samples for each
  sample at 8000 Hz, the modem hears the mean of each group of `k`
  samples, and sends each of its samples `k` times. V.8 has nothing
  above 2225 Hz, so this is sufficient. After V.8, the handshake and the
  mode operate at the rate of the line (section 4.4).

### 3.4 The V.ARC block in V.8 bis

A modem that starts the call with V.8 bis (V.8 bis, 9.9.1) can say in its
CL that it has V.ARC. V.8 follows V.8 bis, as usual.

The block is the block of section 3.1, octet for octet. It goes in the
non-standard information field of the message (clause 8.5/V.8 bis), after
the standard information field. When a message has the block:

- Set bit 7 of the first NPar(1) octet of the identification field
  (non-standard field, Table 5-1/V.8 bis: `0x40` in the octet).
- If the message has the data mode, set the non-standard bit of the data
  mode's NPar(2) (bit 6 of its first octet, `0x20`, Table 6-3a/V.8 bis).

Example: a CL with the V.8 start-up, ACK(1), data with transparent, V.42
and V.34, and the block with flags `0x05` (QAM, two wires):

```
22 C9 80 80 81 23 D0 09 FF FF 04 42 69 6E 4D 01 05
```

The rules:

- A modem puts the block in its CL and CLR if it was set to a V.ARC mode.
- When the CL from the far modem has the block and the modem was set to
  a V.ARC mode, the MS selects V.ARC. That MS has the data mode with
  only the transparent bit and the non-standard bit, and no modulation.
  It asks for ACK(1), and has the block of the modem that sends the MS.
  Its identification field does not ask for the V.8 start-up. For
  example, with flags `0x00`:

  ```
  21 C8 80 80 81 E1 09 FF FF 04 42 69 6E 4D 01 00
  ```

- A modem that receives an MS with the block and no modulation, and that
  was not set to a V.ARC mode, sends NAK(3).
- After the ACK(1), V.8 starts as after any MS for data. The station that
  received the MS is the answerer of V.8. Each V.8 menu has the block of
  section 3.2, and the V.ARC handshake follows V.8 (section 3.3).
- A modem that does not know the block ignores it (clause 8.5/V.8 bis).
  Then the MS selects a usual mode, and V.8 can still find V.ARC in the
  two menus.

Note: an MS that selects V.ARC does not select the mode. The V.ARC
handshake selects the mode.

## 4. The V.ARC handshake

The handshake has the shape of a V.8 bis transaction: a capabilities list
(CL), a mode select (MS) and an acknowledgement (ACK).

### 4.1 The signal

| Item | Value |
|---|---|
| Modulation | DBPSK. A bit 0 changes the phase of the carrier by 180 degrees. A bit 1 does not change it |
| Rate | 300 bit/s (300 baud) |
| Carrier of the caller | 1200 Hz |
| Carrier of the answerer | 2400 Hz |
| Pulse | Root raised cosine, roll-off 0.5 |
| Length of the pulse | 5 symbols on each side of its centre. The pulse is multiplied by a raised cosine taper over its last 2 symbols on each side |
| Level | Amplitude 0.25 of full scale at the centre of a symbol (about -15 dBFS RMS) |
| Sample rate | The rate of the line of the modem. On a G.711 call it is 8000 Hz |

The transmitter shall make each sample as follows:

```
s(t) = 0.25 * sum_k a_k * p(t - k T) * sin(2 pi f_c t)
```

`a_k` is +1 or -1. It starts at +1, and each bit 0 changes its sign.
`p` is the tapered pulse. `T` is 1/300 s. `f_c` is the carrier.

The two bands do not touch: 975 Hz to 1425 Hz, and 2175 Hz to 2625 Hz.
Thus, a modem on one pair of wires can hear the far modem without an echo
canceller.

### 4.2 The probe tones

A modem whose line is 16 000 Hz or slower shall add seven tones to its
handshake signal. The tones start with the first sample of the handshake.
They stop when the handshake stops. Each tone has amplitude 0.04. The
frequency of each tone is a fraction of the sample rate:

| Fraction | At 8000 Hz |
|---|---|
| 0.225 | 1800 Hz |
| 0.375 | 3000 Hz |
| 0.0125 | 100 Hz |
| 0.025 | 200 Hz |
| 0.45 | 3600 Hz |
| 0.475 | 3800 Hz |
| 0.4875 | 3900 Hz |

The receiver compares the level of the five tones at the edges with the
level of the two tones in the middle. From this, it finds the "fit" for
V.ARC/QAM (section 4.4). The fit is only for V.ARC/QAM. A modem that does
not have V.ARC/QAM may send fit 0 and need not measure the tones.

A BinModem that does not receive the probe tones waits 0.8 s after it
hears the carrier of the far modem. Then it continues with fit 0. Thus, a
modem should send the tones, so that the handshake is fast.

BinModem and D-Modem measure the tones as follows. Each tone has a whole
number of cycles in 0.1 s. The modem measures the power of each tone in
each block of 0.1 s, and keeps the last three blocks.

1. The mean power of the two tones in the middle must be in each of the
   three blocks. Its highest value must be less than 2 times its lowest
   value. If not, the probe is not complete yet.
2. The two tones in the middle must be within 8 times (9 dB) of each
   other. If not, the signal is not a probe. D-Modem also measures the
   line at 0.4 of the sample rate, where there is no tone. The tones in
   the middle must be 20 dB above the line there.
3. A tone at an edge "passes" when its mean power is not less than 1/4
   (6 dB down) of the mean power of the two tones in the middle.
4. Fit 1 if 0.0125 and 0.4875 pass. Else fit 2 if 0.025 and 0.475 pass.
   Else fit 3 if 0.025 and 0.45 pass. Else fit 0.

A modem set to V.ARC/QAM sends its CL (caller) or its MS (answerer)
only when it has the fit. The fit comes from the probe. It is fit 0
after 0.8 s of the far carrier with no probe, or fit 0 after 6 s.

### 4.3 The frames

The handshake uses HDLC frames, as V.8 bis does:

- Flags (`01111110`) between the frames.
- A bit 0 after each five consecutive bits 1 in the frame (bit stuffing).
- A 16-bit frame check sequence (FCS): CRC-16/CCITT as in V.42 and X.25.
  The register starts at `0xFFFF`. The polynomial is reflected (`0x8408`).
  The FCS is the ones complement of the register. Send the low octet of the
  FCS first.

The first octet of each message has the message type in bits 0 to 3, and
the revision (1) in bits 4 to 7:

| Message | Type | First octet | Octets before the FCS | Contents after the first octet |
|---|---|---|---|---|
| MS | `0001` | `0x11` | 14 | The capabilities (12 octets), then the selected mode (1 octet) |
| CL | `0010` | `0x12` | 13 | The capabilities (12 octets) |
| ACK | `0100` | `0x14` | 1 | Nothing |
| NAK | `1000` | `0x18` | 1 | Nothing |
| AGAIN | `1101` | `0x1D` | 1 | Nothing. Only after the handshake (section 4.7) |
| SLOWED | `1110` | `0x1E` | 2 | One octet: the new speed. Only after the handshake (section 4.7) |

A receiver shall ignore a message with a different revision, a different
length or a bad FCS.

### 4.4 The capabilities

| Octet | Contents |
|---|---|
| 0 | Bit 0: one pair of wires (the receiver ignores it). Bit 1: 0 (a receiver rejects a message with this bit set). Bits 2 and 3: the line (refer to the table that follows). Bits 4 to 7: the fit |
| 1 | The modulation that the modem was set to: 0 multicarrier, 1 QAM, 2 PCM. A receiver rejects other values |
| 2 | The number of channels that the modem hears |
| 3 to 5 | The sample rate at which the modem hears, in Hz (24 bits) |
| 6 to 8 | The sample rate at which the modem sends, in Hz (24 bits) |
| 9 to 11 | The baud at which the modem asks the far modem to send, for V.ARC/QAM and V.ARC/PCM. 0 lets the far modem select |

The baud (octets 9 to 11): the modem that receives the direction asks
for it (`+VARC`, section 4.9). The sending modem uses the speed whose
baud is nearest to it, by the ratio of the two. The speeds are 0 to the
slowest. On a line of 16 000 Hz or less with no conversion, they also
include the fits of V.ARC/QAM. The direction starts at that speed and
stays at it.

The line:

| Value | Line |
|---|---|
| 0 | A sound card, or a different line that carries a waveform |
| 1 | A SIP call with 16-bit linear samples |
| 2 | A SIP call in G.711 A-law |
| 3 | A SIP call in G.711 mu-law |

The fit: 0 is the carrier as V.ARC/QAM builds it. 1, 2 and 3 are the three
fits for a narrow line. A later edition will specify them.

Example: the CL of a caller on a mu-law SIP call at 8000 Hz, set to
`VARC`, with one channel and fit 0:

```
12 0C 00 01 40 1F 00 40 1F 00 00 00 00   FCS 18 6D
```

### 4.5 The agreement

The two modems calculate the same result from the two sets of
capabilities. In these rules, "this end" and "the far end" are the two
modems. The rules are symmetrical.

1. Rate out: compare the rate at which this end sends with the rate at
   which the far end hears. The lower rate is the rate of that direction.
   The higher rate shall be a whole number of times the lower rate, and not
   more than 16 times. If not, there is no agreement.
2. Rate back: do the same with the rate at which this end hears and the
   rate at which the far end sends.
3. Modulation: if the two ends asked for the same modulation, use it. If
   not, use the multicarrier modulation.
4. Two wires: set if each end hears and sends at one rate, and at least
   one of the two lines is 0 (sound card). Two SIP calls have a path in
   each direction, and thus no echo.
5. Direct: set if the two lines are the same, not 0, and the two
   directions run at one rate with no conversion.
6. Locked: set if the modulation is PCM and both lines are G.711 (2 or
   3). Both directions must also run at 8000 Hz with no conversion, and
   both ends must ask for baud 0.
7. Fit of a direction: the fit that the receiving end measured, only if
   the modulation is QAM and both directions run at 16 000 Hz or less
   with no conversion. If not, 0.

The rate of a direction can be lower than the rate of the line of an
end (rules 1 and 2). Then that end runs the mode at the rate of the
direction. Its transmitter sends each sample of the mode as `times`
samples of the line, through a low-pass filter (as a slowed mode,
section 11.8). Its receiver takes one sample of `times`, after the same
filter. The probe of the whole band (section 4.8) occurs only when the
two directions run at the rate of the line.

The selected mode octet in MS:

| Bits | Meaning |
|---|---|
| 0 and 1 | The modulation (rule 3) |
| 2 | Two wires (rule 4) |
| 3 | Direct (rule 5) |
| 4 | Locked (rule 6) |
| 5 to 7 | 0 |

`0xFF` tells that there is no agreement.

Example: two modems on a mu-law SIP call at 8000 Hz, both set to `VARC`.
The selected mode is `0x08` (multicarrier, direct).

### 4.6 The transaction

1. Each modem starts with 16 bits 0. These help the far receiver to find
   the symbol clock. Then the modem sends flags.
2. The caller sends CL again and again, with 2 flags between two frames.
3. The answerer receives CL. It calculates the agreement and sends MS again
   and again, with 2 flags between two frames.
4. The caller receives MS. It calculates the agreement. If its selected
   mode octet is the same as the octet in MS, it sends 1 flag and then ACK
   three times. If not, it sends 1 flag and then NAK three times. Then the
   caller stops its handshake signal and starts the mode.
5. The answerer receives ACK and starts the mode. If it receives NAK, the
   call stops.
6. If the answerer receives nothing for 4 s while it sends MS, it starts
   the mode. A caller that sent its ACK is quiet on its carrier.

A modem should stop its signal smoothly: it sends no more bits and lets
the pulses of the last symbols end.

On a line of 16 000 Hz or less, a modem sends its CL or MS only when it
measured the probe tones of the far modem (section 4.2). Until then it
sends flags.

### 4.7 The handshake signal after the handshake

The modulated modes can use the handshake signal again, later in the call:
SLOWED asks the far modem to send more slowly, and AGAIN asks the far modem
to train again. The direct modes (section 7) and V.ARC/PCM locked to G.711
(section 10) do not use these messages.

In a modulated mode, each modem continues to receive the carrier of the
far modem (1200 Hz from the caller, 2400 Hz from the answerer), as in the
handshake. To send a message, a modem sends 16 bits 0, 2 flags, and then
3 times: a flag, the frame and a flag. While it sends the message, it
does not send the samples of the mode, and it continues to receive.

**The speed.** SLOWED has one octet, the speed of the direction:

| Speed | V.ARC/QAM | V.ARC/PCM | V.ARC/DMT |
|---|---|---|---|
| 0 | The carrier as built (2667 baud at 8000 Hz) | 5333 baud at 8000 Hz (section 11.8) | As built |
| 1 to 3 | Slowed 2, 4 or 8 times | Slowed 2, 4 or 8 times | Slowed 2, 4 or 8 times |
| 4 | Not used | Slowed 16 times | Not used |
| 16 to 18 | Fit 1 to 3 (section 11.8) | Not used | Not used |
| 32 and 33 | Wide fit 1 and 2 (section 11.8) | Not used | Not used |

A mode slowed `k` times is the mode as built, with `k` samples of the
line for each sample of the mode (a low-pass interpolation). Each
frequency of the mode is `k` times lower, and each symbol is `k` times
longer. V.ARC/PCM at speed 1 or more does not use the double rate of
section 11.8: it has `k / 2` samples of the line for each sample of the
mode. At the start of the mode, a direction of V.ARC/QAM has the speed of
the fit of the receiving modem (fit 0 is speed 0, fit `f` is speed
`15 + f`). The other directions start at speed 0.

**Asking for a slower speed.** A receiver has read the far modem when it
has corrected 4 codewords since it started at its speed. If it has never
read the far modem, it waits for a time, then it changes to the next
speed and sends SLOWED with that speed:

- From a fit, the next fit. After fit 3, or after wide fit 2, speed 0.
- Else the speed plus 1, up to 3 (4 for V.ARC/PCM). At the slowest speed,
  the modem sends SLOWED again.

BinModem waits `6 + 3 × k` seconds, where the direction is slowed `k`
times (1 for a fit). D-Modem waits `15 + 3 × k` seconds. When a receiver
has read the far modem once, it does not ask again in the call.

**Obeying SLOWED.** The transmitter changes to the speed that SLOWED
gives (V.ARC/QAM: the fit, if the speed is a fit; else not more than the
slowest speed). It starts on the starting table (mark 0). The frames that
wait continue.

**AGAIN.** A modem asks the far modem to train again when its user asks
for a retrain. BinModem also does this on one pair of wires when no
table is agreed for 25 s. It sends AGAIN. When it has sent it, it starts
again: a new transmitter and a new receiver at the speeds of the two
directions, on the starting table. The stream, its numbers and the
frames that are not acknowledged stay. A modem that receives AGAIN
starts again at once. A modem ignores AGAIN for 3 s after it started
again.

### 4.8 The steps of a sound card

On a line faster than 16 000 Hz, a modem does more steps after the
handshake and before the mode (BinModem 6.3.1, and D-Modem):

1. If the two lines are 0 (sound card), each modem probes the whole band
   of the line with a comb of tones, as follows. For V.ARC/QAM, each
   modem then tells the fit that it wants to hear.
2. If the agreement sets the two-wires bit, the two modems take turns on
   the line, as follows. Each modem learns its echo in its own turn.

**The probe.** The band from 0 to `fs / 2` has 256 slots. Slot `s` is at
`s × fs / 512` Hz. The caller sends a tone in slots 1, 5, 9 and on, the
answerer in slots 3, 7, 11 and on, up to slot 246. No modem sends in
the even slots. Thus the two combs can be on one pair of wires at the
same time. Tone `k` of `n` (from 0) has the phase `π × k² / n` and the
amplitude `L × sqrt(2 / n)`, where `L` is the level of the mode (0.2 RMS
of full scale; 6 dB down on two wires). One period of the comb has 512
samples.

A modem starts its comb when the handshake ends. It looks at the line
in windows of a sixth of a second or more, each window half a window
after the last. A window is a power of 2 samples, with a 4-term
Blackman-Harris window. A look is clear when the far tones in slots 31
to 122 have 100 times (20 dB) more power than as many even slots there.
The modem stops after 1 s if it had 6 clear looks, else after 2 s. A far
modem that sent no comb has no clear look: the modem continues with the
carrier as built.

**The choice of a fit (V.ARC/QAM).** From the probe, the modem selects
what it wants to hear: 0 for the carrier as built, or a wide fit 1 or 2
(section 11.8). Then it sends only one eighth of its comb: the tones `k`
with `k mod 8` equal to the choice. Each tone is twice as high, with the
phases of a comb of those tones. It finds the far choice in 3 looks in
a row. The choice is the eighth of the far tones that has more than 90%
of their power and 20 dB more than the even slots. It continues for 0.4
s after it found the far choice, and for 1.5 s at most. Then it sends
with the far choice. A far modem that tells nothing gets the carrier as
built in each direction.

Each modem selects the choice that carries most by its probe. For
each choice it finds the slots of the far comb in the band of the
carrier, and the mean of their noise-to-signal ratios after an
equaliser. Then it compares `baud × log2(1 + SNR / gap)` with a gap of
6 dB. On a good line, this is usually wide fit 1.

**The turns.** The turns use the power of the line, `P`, averaged over about 2 ms.
"Quiet" is less than 1/100 of the power of the far handshake signal.
At the end of step a, the modem keeps `F`, the smaller of `P` and quiet.
"A signal" is more than `10 × F`. While it is not its turn, a modem
sends nothing, and its receiver does not use the line. (BinModem's
transmitter runs and is not heard. D-Modem's transmitter starts at
step d.)

| Step | Caller | Answerer |
|---|---|---|
| a. Quiet | Wait for 0.15 s of quiet, 4 s at most (BinModem: 1.5 s at most). D-Modem also waits 0.5 s at least, so that the far probe or choice can end | Wait for 0.05 s of quiet, 4 s at most |
| b. The caller's turn | Send the mode alone for 2 s | Wait for a signal, 4 s at most. Then wait until `P` is less than 1/100 of the highest `P` of the caller, or less than a signal, for 0.1 s (4 s at most). If no signal comes, go to step c |
| c. The answerer's turn | Wait for 10 ms with no signal (0.5 s at most). Then wait for a signal, 4 s at most, and count 2 s from its start. If no signal comes, go to step d | Send the mode alone for 2 s |
| d. Both | Start the mode | Start the mode |

In its own turn, a modem sends the transmitter of the mode. The far
modem does not read it. D-Modem sends blocks of noise. At step d, the
receiver starts on the starting table.

On two wires, each modem sends 6 dB below its level, and its level
stays 6 dB down or more. Two signals in one converter at the full level
can go past full scale.

Each modem learns its echo in its own turn, and cancels it from then
on. D-Modem's canceller (`varc::Echo`) does as follows:

1. In its turn, it keeps what it sends and what it hears.
2. At the end of its turn, it finds the delay of the echo. It compares
   0.25 s of what it heard with what it sent, at each delay from 1
   sample to 0.34 s, with one FFT. The strongest delay must have 40
   times (16 dB) the mean power of all the delays. If not, there is no
   echo.
3. It fits a filter of 4 ms to the echo, by least squares over the last
   0.5 s of its turn. The filter starts 1/8 of its length before the
   strongest delay.
4. It subtracts the output of the filter from each sample that it hears.
   The filter does not change after the turn: the echo of one sound card
   does not move. On a test line, the echo is 45 dB down.

If a modem finds no echo in its turn, it goes back to its level at
step d.

After the turns, a modem that has no table loaded in either direction
for 25 s sends AGAIN. Each time that this does not help, the wait
doubles, to 100 s at most. 30 s with a table loaded since the last
training makes the wait 25 s again. A single-carrier mode waits for at
least 400 000 symbols.

**The clock of a sound card.** The clocks of two sound cards are
different by some 50 parts in a million. D-Modem's receiver on a sound
card (`varc::Clocked`) reads the line through a windowed sinc (64 taps
on each side, Kaiser `β = 9`, 512 phases) at a rate that a loop sets.
At each sync, the receiver of the mode measures how late the far signal
is. DMT measures it by the slope of the phase of the sync symbol
against the first one. QAM and PCM measure it by the match of the sync
word at five samples until the loop finds the far clock. After that,
they measure it by the delay of the equaliser (the slope of its phase
between two frequencies in the band). This measure does not jump with
the noise of one sync word.

The loop is of the second order. It is wide for the first measures.
The loop has found the far clock when one of these conditions is true:

- After 3 measures or more, the time moves less than 0.005 sample from
  one measure to the next (a DMT measure is this precise).
- After 6 measures or more, the error is less than 0.05 sample.
- After 12 measures.

The receiver measures the line for its first table only after that.
Then the loop of QAM and PCM is narrow at once (critically damped), so
that the equaliser can follow the time. The loop of DMT is narrow after
12 measures.

A modem that does not do these steps can connect to BinModem: BinModem
probes for 2 s, waits 4 s for quiet and 4 s for a turn, and then
continues. The call is then loaded about 10 to 17 s after the
handshake, against 7 to 11 s with the steps.

### 4.9 A mode set by hand

`AT+VARC=<baud>,<code>,<bits>` sets what a V.ARC/QAM or V.ARC/PCM call
asks the far modem to send with. 0 for a value lets the modem select
it.

- `<baud>` (0, or 250 to 128 000) goes in the capabilities (section
  4.4).
- `<code>` (0 to 99): the percentage of each codeword that is data.
- `<bits>` (0 to 24): the bits of each symbol.

The receiver asks for a table with these values. If only one of the two
is set, the receiver selects the other from the line.

`AT+MS=VARC2W` (and `VARCQ2W`, `VARCP2W`) is the mode without `2W`, with
bit 2 of the flags of the V.8 block set (section 3.3). The agreement does
not use the bit.

## 5. The framing layer

All V.ARC modes use the same framing layer. A mode gives room for a number
of octets in each block. The framing layer fills that room.

### 5.1 The layout of a block

The room of a block is `C` octets. Each Reed-Solomon codeword has `P` check
octets.

1. The number of codewords is `W = ceil(C / 255)`.
2. Each codeword has `floor(C / W)` octets. The first `C mod W` codewords
   have one octet more.
3. Each codeword has `P` check octets. The remainder are payload octets.
4. The payload of the block is the sum of the payload octets of all the
   codewords.

A layout is not valid if `C < P + 11`, or if a codeword has `P + 1` octets
or fewer.

Example: V.ARC/G.711 has `C = 952`. With `P = 48`, there are 4 codewords of
238 octets, and the payload is 760 octets.

### 5.2 Reed-Solomon

- The field is GF(256) with the polynomial x^8 + x^4 + x^3 + x^2 + 1
  (`0x11D`). Alpha is 2.
- The generator polynomial is (x - a^0)(x - a^1) ... (x - a^(P-1)).
- A codeword is the payload octets and then the check octets. The first
  octet is the coefficient of the highest power.
- A short codeword is the full code with zero octets that are not sent at
  the start.
- `P = 0` means no code. The payload octets go as they are.

This is the same code as `dsp/rs.cpp` in D-Modem (the inner code of V.cvm).

### 5.3 Interleaving

The octets of the codewords go on the line one column at a time:

```
for i = 0 to (length of the longest codeword) - 1:
    for each codeword w, in order:
        if codeword w has an octet i: send octet i of codeword w
```

### 5.4 The scrambler

The framing layer XORs all `C` octets of the block with a sequence. The
sequence starts again at the start of each block.

- Generator: x^15 + x^14 + 1.
- Start state of the 15-bit register: `0x4A80`.
- For each bit: `b = bit 14 XOR bit 13` of the register. Shift the
  register one bit to the left, put `b` in bit 0 and keep 15 bits.
- For each octet: take 8 bits `b`, the first one as the most significant
  bit of the mask. XOR the octet with the mask.

The first 16 octets of the mask:

```
BF 03 82 09 0C 36 28 B4 F3 BA 29 9C F5 4A 3F BC
```

The transmitter scrambles after it encodes and interleaves. The receiver
descrambles before it de-interleaves and decodes.

### 5.5 The payload

| Offset | Octets | Contents |
|---|---|---|
| 0 | 1 | A count. It increases by 1 (modulo 256) in each block |
| 1 | 2 | The pointer: the offset after the header of the first frame that starts in this block. `0xFFFF` tells that no frame starts in this block |
| 3 | the remainder | Frames, then the idle marker and the filler |

Frames follow one after the other. A frame can continue into the next
block. The continuation starts at offset 3 of the next block.

A frame:

| Octets | Contents |
|---|---|
| 1 | The kind. 0 is not a kind |
| 2 | The length `L` of the body (0 to 8192) |
| `L` | The body |
| 4 | A CRC-32 of the kind, the length and the body. This is the 32-bit FCS of V.42: the register starts at `0xFFFFFFFF`, the polynomial is reflected (`0xEDB88320`) and the CRC is the ones complement of the register. Send the low octet first |

After the last frame, if there is room, the transmitter sends one octet 0
(the idle marker). Then it fills the room with filler octets. Each filler
octet is bits 24 to 31 of `x`, where `x = x * 1664525 + 1013904223`
(modulo 2^32) is calculated before each octet. The value of `x` continues
from block to block. Its start value is 0 for channel 0. The receiver
ignores the filler.

Example: an ACK frame (kind 4) whose body is the number 0:

```
04 04 00 00 00 00 00   7B B9 B2 F2
```

### 5.6 Rules for the receiver

- A codeword that does not decode makes the payload from that codeword to
  the end of the block unusable.
- If the header is unusable, the receiver forgets the partial frame.
- The receiver continues a partial frame only if the count of the block
  is the count of the last block plus 1. Also, the last block must be
  usable to its end.
- A frame with a bad CRC is discarded.
- A frame with a length of more than 8192 stops the read of the block.
- In a block with no code (`P = 0`), a frame with a bad CRC counts as one
  failed codeword.

## 6. The link layer

### 6.1 Frame kinds

| Kind | Name | Body |
|---|---|---|
| 2 | TABLE | A mark (1 to 3), then a table (section 6.2) |
| 3 | DATA | A sequence number (4 octets), then 0 to 1024 octets of the stream |
| 4 | ACK | The next sequence number that the receiver expects (4 octets), then a bit map |
| 5 | RESET | Nothing |
| 6 | REPORT | What this modem hears (section 6.6) |
| 7 | LEVEL | Nothing |
| 8 | TABLE_FOR | A channel number, a mark, then a table |
| 9 | SQUEEZE | The compression agreement (19 octets, section 6.7) |

A receiver shall ignore a kind that it does not know.

### 6.2 Tables

A table tells the far transmitter how to send. The receiver of a direction
selects the table, because it measured the line. The table goes back to the
transmitter in the other direction.

| Octets | Contents |
|---|---|
| 1 | The number of check octets in each codeword (`P`) |
| 2 | The number `N` of entries |
| 2 for each run | The entries, as runs: a count (1 to 255), then a value |

The meaning of the entries depends on the mode. In V.ARC/G.711 there is one
entry, 8. In V.ARC/L16 there is one entry, 16.

Example: the table with `P = 48` for V.ARC/G.711 is `30 01 00 01 08`.

### 6.3 Marks

Each table has a mark: 0, 1, 2 or 3. Mark 0 is the starting table of the
mode. The transmitter puts the mark of its table in each sync word or sync
symbol.

1. The receiver selects a table. It gives the table the next mark, in the
   order 1, 2, 3, 1, 2, 3. It does not use the mark that it receives at
   that time.
2. The receiver sends the table in a TABLE frame in each block, until it
   receives a sync word with that mark.
3. The transmitter receives the TABLE frame. It ignores a mark that it
   uses now. At the start of its next block, it uses the table and its
   mark.
4. There is no other acknowledgement.

The receiver sends TABLE frames before the other frames of a block.

### 6.4 Recovery

- A receiver that loses two blocks in a row sends RESET in each block.
- A transmitter that receives RESET goes back to mark 0, at the start of
  its next block.
- A receiver that uses a mark other than 0 and receives no frame for
  2.5 s starts again. It puts its own transmitter on mark 0, sends RESET
  and measures the line again.
- A receiver whose table is its own selection, and for which nearly every
  codeword fails for 1 s, does the same.
- A receiver that receives a mark for which it has no table asks for
  mark 0 with RESET.

### 6.5 Retransmission

DATA frames carry the stream. The method is selective repeat.

- The sequence number starts at 0 and increases by 1 for each new DATA
  frame (modulo 2^32).
- A DATA frame has 1024 octets of the stream or fewer. The transmitter
  should use no more than the payload of the block minus 16, and not less
  than 32.
- A maximum of 512 DATA frames can be unacknowledged.
- The receiver sends an ACK after it receives a DATA frame. The ACK has the
  next sequence number that it expects. A bit map follows if the receiver
  holds frames after a gap. Bit `i` of the map (bit `i mod 8` of octet
  `i / 8`) tells that the receiver holds frame `expected + 1 + i`. The map
  has a maximum of 64 octets.
- The receiver ignores a DATA frame that is 512 frames or more after the
  expected number, or before it. It still sends an ACK.
- The transmitter sends a frame again if it receives no acknowledgement
  in twice the round-trip time plus 50 ms. It sends a frame again after one
  round-trip time if the far receiver holds a later frame and not this one.
- ACK frames go before the other frames of a block.

### 6.6 REPORT and LEVEL

Each modem sends a REPORT once a second. The REPORT tells what the modem
received in that second:

| Octet | Contents |
|---|---|
| 0 | 1: the version |
| 1 | The level, as -2 times its value in dBFS (0 to 255) |
| 2 | The peak, as -2 times its value in dBFS |
| 3, 4 | Samples at full scale (0 to 65535) |
| 5, 6 | The SNR in units of 0.1 dB |
| 7 | The reduction of the level of the sender, in units of 0.5 dB |

In the modulated modes, a modem can decrease its level when the far modem
reports clipped samples. Then it sends LEVEL on mark 0, and the far modem
measures the line again. The direct modes (section 7) do not change their
level. They ignore the contents of a REPORT.

### 6.7 SQUEEZE

SQUEEZE frames agree on the compression of the stream (section 12). A
modem that has no compression does not send SQUEEZE frames and ignores
them. The far modem then sends the stream without compression.

The body has 19 octets. Each number is little-endian.

| Octets | Field | Value |
|---|---|---|
| 0 | Version | 1 |
| 1 | Can | The methods that this modem has: bit 0 V.42bis, bit 1 V.44, bit 2 LZ |
| 2 | Method | The method of this modem's stream, or 0 if it has none yet |
| 3 to 10 | At | The octet of this modem's stream where the method starts. All ones if there is none |
| 11 to 18 | Heard | The At of the far modem, as this modem knows it. All ones if there is none |

A SQUEEZE frame goes before the DATA frames, in the urgent queue, as an
ACK frame does. It is not numbered and it is not sent again as a DATA
frame is. Section 12.1 gives when a modem sends it.

### 6.8 More than one channel

BinModem 6.3.1 sends one signal on all the channels of a sound card, and
hears the mean of the channels. Thus, the capabilities give one channel.
(A signal on each channel, with the data of each, made a call that did
not work. That occurred when only one channel had a path in each
direction.) D-Modem does the same: `dmodem_process_frames()` of
libdmodem takes the samples of a card with more than one channel.

The frames have room for more than one line. Each line has its tables,
and DATA frames go on the line that has room first. TABLE_FOR carries a
table for a different line. A SIP call has one line.

### 6.9 Codes

In a modulated mode (V.ARC/DMT, and later V.ARC/QAM and V.ARC/PCM), the
receiver selects the bits of each carrier or symbol and the code
together. For each code in this table, it calculates the bits with the
margin of the code. Then it selects the code that gives the highest
payload rate.

| Rate of the code | Margin under the Shannon bound |
|---|---|
| 1.0 (no check octets) | 11.5 dB |
| 0.99 | 10.0 dB |
| The default (16 check octets) | 8.0 dB |
| 0.75 | 5.0 dB |
| 0.5 | 3.0 dB |
| 0.33 | 2.0 dB |
| 0.25 | 1.5 dB |

The number of check octets `P` for a code of rate `r` on a block of `C`
octets:

1. If `r` is more than 0.995, `P = 0`.
2. If `r` is more than 0.97, `P = 2`.
3. If not: `W` = `C / 255`, rounded up (minimum 1), and `n = C / W`
   (rounded down). `P` = `(1 - r) * n`, rounded to the nearest integer
   (0.5 rounds up). Then `P` is limited to the range 16 to the larger of
   `n - 8` and 16, and to 246 or less.

Example: `r = 0.75` and `C = 765` give `P = 64`. `r = 0.25` and
`C = 1000` give `P = 188`.

## 7. The direct modes

On a SIP call, the numbers that the call carries can be the data. The
handshake selects a direct mode when "direct" is set (rule 5 of section
4.5) and the modulation is multicarrier:

| Line | Mode |
|---|---|
| G.711, A-law or mu-law, the same law at the two ends | V.ARC/G.711 |
| 16-bit linear | V.ARC/L16 |

If the call changes the numbers on the path, the receiver never finds a
sync word. Then the call continues as V.ARC/DMT (section 7.5).

### 7.1 V.ARC/G.711

| Item | Value |
|---|---|
| Symbol | One G.711 codeword (octet) |
| Superframe | A sync word of 48 octets, then a block of 952 octets |
| Superframes | 8 each second at 8000 codewords each second |
| Starting table (mark 0) | `P = 48` |
| Rates | `P = 48`: 48 640 bit/s. `P = 16`: 56 832 bit/s. `P = 0`: 60 928 bit/s |

The codewords are the octets that the network carries, after the
inversions of G.711. That is, the octet that the transmitter gives to RTP
is the octet that the far receiver gets from RTP.

The sync word of mark `m` comes from a xorshift generator:

```
x = 0x3C5AA5C3 XOR (m * 0x9E3779B9)      (modulo 2^32)
repeat until there are 48 octets:
    x = x XOR (x << 13)
    x = x XOR (x >> 17)
    x = x XOR (x << 5)                     (all modulo 2^32)
    o = bits 8 to 15 of x
    if o is not 0xFF, 0x7F, 0xD5 or 0x55: keep o
```

The sync words:

```
mark 0: C7 CB 75 CA C5 36 E4 05 10 01 B2 BE 98 64 6B 4B 00 7D 95 71 82 86 8C 06
        F1 0F F9 6E 1D ED 97 9F 5B 59 C4 05 9D 5C 1F E4 9A E1 9A 77 35 D1 58 9F
mark 1: 81 9E FA 62 A8 E4 CD E8 FE 52 1B 16 10 35 1B 0D EA BD 09 38 CE 6F 22 F2
        08 CD BA B8 26 77 57 40 25 38 0C ED CD B0 44 9B 16 A8 F2 71 09 B7 CA 7B
mark 2: 4B E1 C6 BA AB 65 2E 0B F3 C4 D2 0F 1D A1 5C E6 16 FA 1E 37 9D BC FA 15
        75 A4 70 CE 57 3D 41 65 E9 3A 2F 3C 73 D2 8E C2 CA C9 A2 1B CB 2D 1B E0
mark 3: 14 B2 DB 60 E9 D7 6D 1D F0 39 2B 18 D1 B5 80 5E 13 20 9F 3A 31 3E 76 36
        75 83 A6 F6 98 BC 75 7D 14 15 75 0D 5A 54 7D CD E7 BA 2E 14 95 EB A7 8D
```

The block is the `C = 952` octets of the framing layer (section 5), in
order. A transmitter that has no block sends `0x55` in its place.

### 7.2 Erasures in G.711

The receiver marks some octets as erasures. The Reed-Solomon decoder
corrects two times more erasures than errors.

- The silence codeword is `0xFF` in mu-law and `0xD5` in A-law. A lost
  packet arrives as a run of silence codewords.
- In a run of 8 or more silence codewords, all the octets of the run are
  erasures.
- mu-law has two codewords for zero: `0xFF` and `0x7F`. A path that decodes
  and encodes again changes `0x7F` into `0xFF`. Thus, the receiver reads
  `0x7F` as `0xFF`, and each `0xFF` is an erasure.

### 7.3 The table of a G.711 receiver

The receiver selects only the number of check octets:

1. When it finds the first sync word, it asks for `P = 48`.
2. After 40 blocks in a row (5 s) with no run of 8 or more silence
   codewords, it asks for the light code: `P = 0` in A-law, `P = 16` in
   mu-law.
3. After a block with such a run, or when codewords fail, it asks for
   `P = 48` again.

Mark 0 always has `P = 48`.

### 7.4 Sync and loss

1. The receiver looks for a sync word of any mark at each octet. When it
   finds one, the block starts at the next octet.
2. After each block, the receiver expects a sync word in the next 48
   octets. If it finds one, it continues with the next block.
3. If it does not find one, and the 48 octets have a silence codeword, it
   supposes a lost packet. It continues with the next block at the
   expected position. It does this a maximum of 4 times in a row.
4. If not, the block is lost, and the receiver looks for a sync word again
   (step 1).

### 7.5 Fallback

A modem in a direct mode that has not loaded its channel (refer to the
note) stops the direct mode in these conditions:

- It has found no sync word for 4 s after the start of the mode.
- 10 s have elapsed since the start of the mode.

Then it starts again as V.ARC/DMT (section 9) at the rate of the call. The
agreement of the handshake stays. The handshake does not occur again. The
stream and its sequence numbers stay. The link layer starts again with
mark 0.

Note: a channel is loaded when the far transmitter uses a table that this
receiver asked for, and this transmitter uses a table that the far
receiver asked for.


### 7.6 V.ARC/L16

| Item | Value |
|---|---|
| Symbol | One 16-bit linear sample, two octets, the most significant octet first |
| Superframe | A sync word of 64 samples, then a block of 2000 samples (4000 octets) |
| Starting table (mark 0) | `P = 48` |
| Light code | `P = 0` |
| Silence | The sample 0 |

The sync word of mark `m` comes from the same generator as in section 7.1,
with the start value `0xA5C33C5A XOR (m * 0x9E3779B9)`. Each sample is
bits 8 to 23 of `x`. A sample of 0 becomes `0x5A5A`. The first 8 samples
for mark 0 are `4BB2 9D8A A446 1EA1 CFB9 CBEA 481C 6C8F`.

The other rules are the rules of V.ARC/G.711, with 8 samples of 0 in a row
as the start of a hole. There is no "two codewords for zero" rule.

## 8. Timers

| Timer | Value |
|---|---|
| Quiet time after V.8 | 0.4 s |
| Wait for the probe tones of the far modem, after its carrier | 0.8 s |
| Wait for the probe tones, in total | 6 s |
| Answerer: wait for ACK | 4 s after the last message received |
| REPORT | Each 1 s |
| No frame received on a table other than mark 0 | 2.5 s |
| Nearly all codewords fail, on a table of this receiver | 1 s |
| Direct mode: no sync word | 4 s |
| Direct mode: no loaded channel | 10 s |
| Direct mode: clean blocks before the light code | 40 blocks |

## 9. V.ARC/DMT

V.ARC/DMT is the multicarrier mode. The handshake selects it when the
modulation is multicarrier and "direct" is not set (section 4.5). A direct
mode that fails also continues as V.ARC/DMT (section 7.5).

The signal is real and at baseband. It is not modulated onto a carrier
frequency.

### 9.1 The plan

| Item | Value |
|---|---|
| Body of a symbol (`n` samples) | 512 below 30 kHz, 1024 below 60 kHz, 2048 below 120 kHz, 4096 at 120 kHz and more |
| Guard (`g` samples) | `n / 16`, a copy of the last `g` samples of the body, sent before the body |
| Carriers | `k` = 1 to `n / 2 - 1`, at `k * fs / n` Hz. Carrier 0 is not used |
| Highest carrier with bits (`top`) | `(n / 2) * 43 / 50`, rounded down |
| Pilot carriers | Each `k` with `k mod 32 = 16`. A pilot always sends its known point |
| Superframe | One sync symbol, then 32 data symbols |
| Level | 0.16 RMS (-16 dBFS) |

At 8000 Hz: `n = 512`, `g = 32`, the carriers are 15.625 Hz apart,
`top = 220`, and a superframe is 17 952 samples (2.244 s).

**Known points.** Each symbol has a row of known points, one point for
each carrier `k` = 0 to `n / 2 - 1`. Rows 0 to 3 are the sync rows, one
for each mark. Rows 4 to 35 are for the data symbols 1 to 32. The rows
come from a xorshift generator. The start value depends on the colour
`c`:

```
x = 0x5EEDA5C1 XOR (c * 0x9E3779B9)        (modulo 2^32)
for each row, for each carrier k from 0:
    x = x XOR (x << 13)
    x = x XOR (x >> 17)
    x = x XOR (x << 5)                     (all modulo 2^32)
    I = +sqrt(1/2) if bit 8 of x is 1, else -sqrt(1/2)
    Q = +sqrt(1/2) if bit 9 of x is 1, else -sqrt(1/2)
```

The caller sends with colour 0. The answerer sends with colour 8. Thus,
each receiver uses the colour of the far modem.

Example, the signs of (I, Q) for carriers 0 to 7:

| Colour | Row 0 | Row 1 |
|---|---|---|
| 0 | `+- ++ ++ -- ++ +- +- ++` | `-+ +- ++ ++ ++ ++ -+ -+` |
| 8 | `+- +- ++ +- ++ +- -- +-` | `-- -- ++ -+ +- ++ +- +-` |

### 9.2 The points

A point of `b` bits has `bi = ceil(b / 2)` bits on the I axis and
`bq = floor(b / 2)` bits on the Q axis. For an even `b` the grid is
square. For an odd `b` it is a 2:1 rectangle. `b` is 0 to 24.

1. The value `v` of the point has `b` bits. Its high `bi` bits go to I.
   Its low `bq` bits go to Q.
2. Each axis is a Gray-coded ladder of `M = 2^m` levels: the index is the
   Gray decode of the value (`i = v XOR (v >> 1) XOR (v >> 2) ...`), and
   the level is `2i - (M - 1)`.
3. The point is `(I level, Q level)` times `s`. `s` gives a mean power of
   1: `s = 1 / sqrt(((2^bi)^2 - 1 + (2^bq)^2 - 1) / 3)`.

Example: a point of 2 bits with `v = 2` is `(+sqrt(1/2), -sqrt(1/2))`.

The bits of a block go to the points in order. The first bit of the block
is bit 0 of its first octet. The first bit that a point takes is bit 0 of
its value.

### 9.3 The symbols

The transmitter makes each symbol from a point `X(k)` for each carrier.

- The sync symbol: each carrier sends the known point of the sync row of
  the mark in use.
- A data symbol under a table of mark 1, 2 or 3: in order of `k`, each
  carrier with `b > 0` bits in the table sends a point of `b` bits from
  the block. Each other carrier sends its known point.
- A data symbol under the starting table (mark 0): refer to section 9.4.

The samples of the body are

```
x(i) = 2 * s * Re( sum over k = 1 .. n/2 - 1 of X(k) * exp(+j 2 pi k i / n) )
s = 0.16 / sqrt(2 * (n/2 - 1))
```

for `i` = 0 to `n - 1`. The transmitter sends the last `g` samples of the
body, then the body. A sample that is more than 1.0 or less than -1.0 is
sent as 1.0 or -1.0.

### 9.4 The starting table and the groups

**The starting table (mark 0)** must operate on a line about which nothing
is known. Each data symbol carries 48 points of 2 bits. Each point goes on
many carriers:

1. The carriers `k` = 2 to `top`, without the pilots, get a turn number
   0, 1, 2 and so on, from the lowest carrier.
2. Carrier `k` with turn `t` sends point `t mod 48`, multiplied by its
   known point in the row of the symbol.
3. The other carriers (1, the pilots, and those above `top`) send their
   known points.

The receiver adds the copies of each point, with a weight for the quality
of each carrier. As a table, mark 0 has `P = 64` and 2 bits on the first
48 carriers that have a turn: 96 bits a symbol.

**Groups.** The data symbols of a superframe are divided into groups. A
group is one block of the framing layer (section 5).

- A group has 1, 2, 4, 8, 16 or 32 symbols: the smallest of these that
  holds 200 octets or more (`group * bits / 8`), or 32.
- The room of the block is `C = group * bits / 8` octets, rounded down.
  `bits` is the sum of the bits of all the carriers of the table.
- `P` is the check octets of the table.

At 8000 Hz the starting table gives groups of 32 symbols, `C = 384`,
`P = 64`, and a payload of 256 octets in each superframe: 912 bit/s.

**Tables.** A V.ARC/DMT table (section 6.2) has `n / 2` entries: the bits
of each carrier, 0 to 24. The transmitter ignores the entries of carrier 0
and of the pilots. It uses a new table, or mark 0 after RESET, from the
next sync symbol. The sync symbol of each superframe gives the mark of the
table of its data symbols. A loaded table usually has `P = 16` or the `P`
of its code (section 6.9).

### 9.5 The receiver

How the receiver operates is the choice of the implementer. It must do
these tasks:

1. Find the symbols (the guard is a copy of the end of the body) and the
   sync symbol (it matches one of the four sync rows).
2. Find the mark from the sync symbol of each superframe.
3. Measure the signal-to-noise ratio of each carrier on the starting
   table.
4. Select the table: for each code of section 6.9,
   `b(k) = floor(log2(1 + SNR(k) / gap))`, limited to 0 to 24, with
   `gap` the margin of the code. Carrier 0, the pilots and the carriers
   above `top` get 0. Then select the code that gives the highest payload
   rate.
5. Ask for a lower table when codewords fail (section 6.4), and for a
   higher table when the line stays better than the table.

The level control of section 6.6 applies.

### 9.6 Rates on a G.711 call

| Table | Rate in each direction |
|---|---|
| Mark 0 (starting table) | 912 bit/s |
| Loaded, G.711 with no other impairment | about 25 000 bit/s |
| Loaded, with a 6 dB digital pad | about 22 000 bit/s |

## 10. V.ARC/PCM locked to G.711

The handshake selects this mode when "locked" is set (rule 6 of section
4.5). Then the two modems asked for PCM, the two lines are G.711, and
the two directions run at 8000 Hz. In this mode each sample is one
codeword of the law of the transmitter. The receiver learns what each
codeword arrives as, and it selects the codewords that the far
transmitter uses.

The laws at the two ends can be different. The network then changes each
codeword into the nearest codeword of the other law. The receiver learns
the result.

### 10.1 The superframe

| Item | Value |
|---|---|
| Symbol | One codeword of the law of the transmitter |
| Superframe | A sync word of 48 codewords, then a block of 952 codewords |
| Superframes | 8 each second |
| Bits a codeword | 1 (the starting table), or 1 to 7 (a loaded table) |
| Block | `C = 119 × b` octets, with `b` the bits a codeword |
| Starting table (mark 0) | `b = 1`, `P = 48` |

The sign of a codeword is bit 7: 1 is positive, 0 is negative. This is
true in the two laws, after the inversions of G.711. A network keeps the
sign of a level, so the sync word is in the signs.

### 10.2 The sync word

The signs of the sync word of mark `m` come from a 64-bit xorshift
generator:

```
x = 0x9E3779B97F4A7C15 XOR (m * 0xBF58476D1CE4E5B9)    (modulo 2^64)
repeat 4 times:
    x = x XOR (x << 13)
    x = x XOR (x >> 7)
    x = x XOR (x << 17)                                 (all modulo 2^64)
s = bits 16 to 63 of x                                  (48 bits)
```

Sync codeword `i` (0 to 47) has the sign of bit `47 - i` of `s`, and
bits 0 to 6 equal to `0x2A`. For mark 0, `s` is `0x305F050C368D`.

### 10.3 The starting table

Codeword `i` of the block (0 to 951) carries one bit in its sign. Bits 0
to 6 of the codeword are its size:

```
size(i) = ((i + floor(i / 128)) * 53) modulo 128
```

Each size occurs once in 128 codewords. Thus, the receiver hears each of
the 256 codewords of the transmitter about 7 times in each block. The
places of one size are 127 codewords apart, so an impairment on each
sixth codeword (a robbed bit) touches all the sizes.

The bits of the block are in order: bit `i` of the block is bit `i mod 8`
of octet `floor(i / 8)`. A transmitter that has no block sends the bits
1, 0, 1, 0 and so on.

### 10.4 A loaded table

A loaded table is a set of `2^b` codewords, with `b` from 1 to 7. The
table has 32 entries. Each entry is a map of 8 codewords: codeword `c` is
in the set if bit `c mod 8` of entry `floor(c / 8)` is 1. A transmitter
ignores a table that does not give a set of 2, 4, 8, 16, 32, 64 or 128
codewords.

Number the codewords of the set from 0, lowest octet first. Codeword `i`
of the block carries bits `b × i` to `b × i + b - 1` of the block. The
first bit is bit 0 of the number of the codeword in the set.

The layout of the block is `C = 119 × b` with the `P` of the table. If
that layout is not valid (section 5.1), the layout has `P = 16`.

| Set | Payload with `P = 0` |
|---|---|
| 128 codewords (`b = 7`) | 53 312 bit/s |
| 64 codewords (`b = 6`) | 45 696 bit/s |
| 8 codewords (`b = 3`) | 22 848 bit/s |

### 10.5 The receiver

How the receiver operates is the choice of the implementer. BinModem
6.3.1 does these tasks:

1. Hunt for a sync word with all 48 signs correct. Where it expects a sync
   word, it accepts 4 wrong signs. It can miss 4 sync words in a row
   before it hunts again.
2. In each block of the starting table, record what each codeword
   (sign and size) arrives as. A codeword that arrives as more than 4
   levels "moves": the receiver keeps its mean and its spread.
3. After 8 blocks of the starting table, and after each 8 more, select
   the set. Use only codewords heard 3 times or more, and not one that
   can arrive as silence. From the lowest level up, keep each codeword
   that arrives more than 3 times the sum of the two spreads above the
   last codeword kept. Then remove one of the closest pair until the
   count is a power of 2, at most 128.
4. If the set has fewer than 8 codewords, ask for nothing.
5. Mark as erasures a run of 8 or more silence codewords (a lost packet),
   and a codeword that is too far from each codeword of the set.
6. Ask for `P = 48` after a block with an erasure. Ask for `P = 0` after
   40 blocks in a row without one.
7. When codewords fail, ask for `P = 48`, then for a set with one bit
   less.

The level control of section 6.6 does not apply: the codewords are the
data.

### 10.6 Fallback

The rules of section 7.5 apply, with the same times. When this mode
stops, the call continues as V.ARC/PCM, the waveform, at 5333 baud.

## 11. V.ARC/QAM and V.ARC/PCM as waveforms

The handshake selects V.ARC/QAM when the modulation is QAM. It selects
V.ARC/PCM as a waveform when the modulation is PCM and "locked" is not
set. V.ARC/PCM locked (section 10) also continues as this waveform when
it stops (section 10.6).

### 11.1 The shape

The two modes are built for 48 000 samples each second, at 3 samples
for each symbol (16 000 baud). A modem runs the mode at a different rate
as section 11.8 specifies.

| Item | V.ARC/QAM | V.ARC/PCM |
|---|---|---|
| Carrier at 48 000 Hz | 10 500 Hz | None (baseband) |
| Points | QAM: the grids of section 9.2 | Levels on one axis: the ladders of section 9.2 |
| Pulse | Root raised cosine, rolloff 0.2 | The same |
| Level (RMS against full scale) | 0.2 | 0.2 |

The pulse has 144 taps:

1. Calculate the root raised cosine at `t = (i - 72) / 3` symbols for
   `i` = 0 to 144 (145 taps). Divide each tap by the square root of the
   sum of the squares.
2. Remove the last tap.
3. Multiply tap `i` by the Kaiser window
   `I0(8 × sqrt(1 - r^2)) / I0(8)`, with `r = (i - 72) / 72`.
4. Multiply all the taps by one number, so that the sum of the squares
   is 3.

The transmitter keeps the last 48 symbols. Sample `p` (0, 1 or 2) of a
symbol period is `e = Σ s(j) × pulse(3j + p)`, with `s(0)` the newest
symbol. For PCM the sample is `0.2 × Re(e)`. For QAM the sample is
`0.2 × sqrt(2) × Re(e × exp(jθ))`, and `θ` increases by
`2π × carrier / 48000` after each sample. The transmitter clips a sample
to -1 to 1.

The points have a mean power of 1. A PCM ladder of `b` bits has the odd
levels of section 9.2 times `sqrt(3 / (4^b - 1))`.

### 11.2 The superframe

| Item | Value |
|---|---|
| Superframe | A sync word of 128 symbols, then 16 groups of 248 data symbols (4096 symbols) |
| Block | 1, 2, 4, 8 or 16 groups: the fewest that hold 200 octets or more |

The transmitter asks the link layer for the octets of a block at the
first symbol of the block. A new table starts at the next sync word.

### 11.3 The sync word

The sync word of mark `m` and colour `c` (the caller sends colour 0,
the answerer colour 8):

```
x = 0x00C0FFEE XOR (c * 0x9E3779B9)      (modulo 2^32)
for each symbol i = 0 to 127:
    x = x XOR (x << 13)
    x = x XOR (x >> 17)
    x = x XOR (x << 5)                     (all modulo 2^32)
    a = +1 if bit 8 of x is 1, else -1
    b = +1 if bit 9 of x is 1, else -1
    QAM: the point (a + jb) / sqrt(2)
    PCM: the level a
```

Multiply the symbols of each quarter (32 symbols) by a sign. The signs
of the four quarters are `+1, A, B, A × B`. `A` is -1 if bit 0 of the
mark is 1, else +1. `B` is -1 if bit 1 of the mark is 1, else +1.

### 11.4 Tables

| Entries | Table |
|---|---|
| 1: `b` | A plain grid of `b` bits a symbol: QAM 2 to 24, PCM 1 to 16 |
| 2: `w`, `f` | QAM only: the trellis code of section 11.6, with `8w + (f AND 7)` data bits for each frame of 8 symbols (24 to 196) |
| 3: `w`, `f`, 1 | QAM only: the low-density parity-check code of section 11.10, with `F = 8w + (f AND 7)` data bits for each frame of 8 symbols (36 to 203). Its block is 8 groups (1984 symbols) |

The starting table is a plain grid of 2 bits (QAM) or 1 bit (PCM). Its
`P` is the `P` of section 6.9 for code rate 0.5 and the room of its
block: `P = 124` for QAM and `P = 109` for PCM.

The data bits of a group:

| Table | Bits a group |
|---|---|
| QAM, plain grid of `b` bits | `248 × b` |
| PCM, plain grid of `b` bits | `31 × (8b - 1)` |
| Trellis code, `F` bits a frame | `31 × F` |

The room of a block is its data bits divided by 8. For the trellis code
the data bits of a block of `n` symbols are `(n / 8) × F - 8`. For the
low-density code the data bits of a block are `248 × F`.

### 11.5 The symbols of a plain grid

The bits of the block are in order, as in section 9.2. QAM: each symbol
takes `b` bits, the first bit as bit 0 of the value, and sends the point
of section 9.2.

PCM: each run of 8 symbols takes `8b - 1` bits. The first symbol takes
`b - 1` bits, and the other symbols take `b` bits each. Then:

1. Calculate the sum `T` of the 8 levels.
2. The transmitter keeps the running sum `S` of all the levels that it
   sent, the sync words included.
3. If `T × S > 0`, or `T = 0` and `S > 0`, invert the 8 values: change
   the top bit (bit `b - 1`) of each value. On a Gray ladder this changes
   the sign of the level.
4. Send the 8 levels and add them to `S`.

The receiver reads the top bit of the first value. If it is 1, it changes
the top bit of the 8 values back.

### 11.6 The trellis code

The trellis code uses the points of the grid of odd whole numbers
`(x, y)`. It has 8 subsets. The subset of a point:

```
a = floor((x - 1) / 2),  b = floor((y - 1) / 2)
subset = ((a AND 1) XOR (b AND 1)) + 2 × (a AND 1)
         + 4 × ((floor(a / 2) + floor(b / 2)) AND 1)
```

The encoder has 64 states. From state `s`, with the two bits `z1` (bit 0)
and `z2` (bit 1) that it reads, it adds the bit `z0 = s AND 1`. The next
state is `s >> 1`, with bit `k - 1` changed by
`(H0(k) AND z0) XOR (H1(k) AND z1) XOR (H2(k) AND z2)` for `k` = 1 to 6.
`H0 = 105`, `H1 = 032` and `H2 = 060` in octal, and `H(k)` is bit `k`.
The subset of the symbol is `z0 + 2 × (z1 + 2 × z2)`.

The grid for `F` data bits a frame:

1. `fine = ceil((F - 100) / 16)` if `F > 100`, else 0. The listed bits
   are `L = F - 16 × fine`.
2. `rest = L - 16`. `inner = max(floor(rest / 8) - 3, 0)`.
   `shell = rest - 8 × inner`.
3. `rings = 1` if `shell = 0`, else `ceil(1.2 × 2^(shell / 8))`.
4. For each subset, list the points with `-H ≤ a, b < H`, with
   `H = (floor(ceil(sqrt(32 × rings × 2^inner / π)) / 2) + 6)` rounded
   down to an even number. Sort the points by the energy of the middle
   of their tile, then by `x`, then by `y`. Keep the first
   `rings × 2^inner` points. Ring `r` is points `r × 2^inner` to
   `(r + 1) × 2^inner - 1`.
5. If `fine > 0`, each listed point is a tile of `2^fine × 2^fine`
   points of its subset, and each symbol has `2 × fine` more bits that
   select the point in the tile. Refer to D-Modem's
   `dsp/varc_trellis.cpp` for the arithmetic of the tiles.
6. Scale the points to a mean power of 1, with the use of each ring that
   the shell mapper gives.

Each frame of 8 symbols takes `shell` bits first. They are the number of
the frame. The shell mapper of V.34 (9.4/V.34) changes the number into
8 rings. The frames of the lowest total of rings come first. The frames
of one total are counted by halves. Then each symbol takes, in order:

1. Two bits for the encoder (`z1`, `z2`).
2. `inner` bits: the point in its ring. The rank of the point in its
   subset is `ring × 2^inner + inner`.
3. `2 × fine` bits: the point in its tile.

A block starts at state 0. In its last 4 symbols, the encoder does not
read its two bits. It uses the first of the 256 runs of 4 two-bit values
(the run number `n`, value `i` = bits `2i` and `2i + 1` of `n`) that
brings it back to state 0. Those symbols still take their other bits.

### 11.7 The receiver

How the receiver operates is the choice of the implementer. It must do
these tasks:

1. Find the sync word, the symbol clock and the mark of each superframe.
2. Measure the signal-to-noise ratio with the starting table.
3. Select a table: a plain grid, or a trellis code, with the `P` of a
   code of section 6.9. A receiver does not have to ask for the trellis
   code. D-Modem asks for the plain grid, the trellis code or the
   low-density code that carries the most. With the trellis code it
   uses no check octets or those of rate 0.99, and a gap of 6 dB or
   5 dB. D-Modem's Viterbi decoder reads every block 2.8 to 3.9 dB from
   the limit of `F / 8` bits a symbol.
4. Follow the level of the far transmitter: it can change (section 6.6).

D-Modem finds the time of the sync word between two samples. It uses a
parabola through the match of the sync word at the best sample and at
the samples each side of it. It then moves its matched filter by that
part of a sample and finds the sync word again (two times at most). Its
equaliser has 97 taps, at a third of a symbol each. A fit with a small
rolloff needs these. Without them, the receiver lost 6 to 20 dB at wide
fit 1, by the part of a sample that the line delayed the signal.

### 11.8 The rate of the line

The mode is built for 48 000 Hz. On a line of `fs` samples each second:

| Mode | How it runs | At 8000 Hz |
|---|---|---|
| V.ARC/QAM | Sample for sample: the baud is `fs / 3` | 2667 baud, 150 to 3350 Hz |
| V.ARC/QAM with fit 1, 2 or 3 | At `3 × baud` samples each second with the carrier and the rolloff of the fit, resampled to `fs` | Refer to the table that follows |
| V.ARC/PCM | Twice as fast: the transmitter makes 2 samples, low-pass filters them, and sends the second. The baud is `2 × fs / 3` | 5333 baud |

The fits (section 4.4) are for a line of 16 000 Hz or less. The
modulation in the shape is unchanged. Only its carrier (`16 000 ×
carrier / baud` Hz at 48 000 Hz) and its rolloff change:

| Fit | Baud | Carrier | Rolloff | At 8000 Hz |
|---|---|---|---|---|
| 1 | `0.4625 × fs` | `0.25 × fs` | 0.05 | 3700 baud, 58 to 3942 Hz |
| 2 | `fs × 3 / 7` | `0.25 × fs` | 0.1 | 3429 baud, 114 to 3886 Hz |
| 3 | `0.375 × fs` | `0.2375 × fs` | 0.2 | 3000 baud, 100 to 3700 Hz |

On a line faster than 16 000 Hz between two sound cards, the probe of
the whole band (section 4.8) selects a wide fit, or the carrier as
built:

| Wide fit | Baud | Carrier | Rolloff | At 48 000 Hz |
|---|---|---|---|---|
| 1 | `0.4 × fs` | `fs × 43 / 192` | 0.07 | 19 200 baud, 10 750 Hz, 480 to 21 020 Hz |
| 2 | `0.375 × fs` | `0.215625 × fs` | 0.1 | 18 000 baud, 10 350 Hz, 450 to 20 250 Hz |

D-Modem makes the shaping filter longer at a small rolloff: 24 symbols
each side of its middle, times `0.4 / rolloff` below rolloff 0.2. Its
tails then do not put the symbols on each other: a clean loop through a
D-Modem transmitter and receiver gives about 71 dB at wide fit 1.

The low-pass filter of V.ARC/PCM has 129 taps:
`sinc × I0(7 × sqrt(1 - r^2)) / I0(7)`, with a cutoff of 0.2325 of the
faster rate and `r = (i - 64) / 64`. The taps add up to 1.

The resampler of a fit is a windowed sinc (Kaiser, `β = 7`) that
reaches 72 input samples each side at the input rate. It has 256 phases
between two input samples, and a straight line between two phases. A
receiver can resample as it chooses.

### 11.9 Rates on a G.711 call

| Mode | Starting table | Loaded, G.711 with no other impairment |
|---|---|---|
| V.ARC/QAM | 2583 bit/s | about 27 000 bit/s with the trellis code (D-Modem's receiver); 37 000 bit/s with fit 1 and the trellis code (BinModem's receiver) |
| V.ARC/PCM | 2250 bit/s | about 20 000 to 22 500 bit/s |

### 11.10 The low-density code

The low-density code is a quasi-cyclic low-density parity-check code. A
receiver asks for it with a table of 3 entries (section 11.4). BinModem
asks for it on a wide line with a high SNR, with `P = 0`. The code can
find a block that it did not read. Thus the block has no Reed-Solomon
checks.

**The code.** A codeword has 7936 bits: 6696 data bits, then 1240 check
bits. The check matrix has 5 rows and 32 columns of squares. Each square
is 248 × 248 bits. A square is empty, or it is the identity matrix turned
by `t` places. Bit `c × 248 + i` of the codeword is bit `i` of column
`c`. Check `r × 248 + z` of row `r` adds bit `(z + t) mod 248` of each
column `c` that has a square in row `r`. A codeword makes each check 0.

The squares, as `column:t`:

| Row | Squares |
|---|---|
| 0 | 0:226 2:34 3:125 5:200 6:11 9:208 10:226 12:237 13:151 15:177 16:118 19:154 20:58 22:55 23:124 25:114 26:30 27:1 28:0 |
| 1 | 0:201 1:168 3:172 4:143 6:149 8:221 10:140 11:245 13:208 14:98 16:61 18:183 20:49 21:114 23:114 24:169 26:239 28:0 29:0 |
| 2 | 0:92 1:97 2:241 7:186 8:240 9:226 10:14 11:26 12:149 17:219 18:131 19:195 20:35 21:126 22:81 27:0 29:0 30:0 |
| 3 | 3:13 4:9 5:201 7:221 8:9 9:154 13:69 14:200 15:73 17:213 18:121 19:9 23:6 24:139 25:188 30:0 31:0 |
| 4 | 1:105 2:245 4:112 5:0 6:210 7:179 11:4 12:201 14:194 15:124 16:183 17:62 21:170 22:218 24:245 25:67 26:189 27:1 31:0 |

Columns 0 to 26 are the data. Columns 27 to 31 are the checks. To make
the checks, let `S_r(z)` be the sum (XOR) of the data bits of check
`r × 248 + z`. Then, for `z` = 0 to 247, with indexes mod 248:

1. Column 27: `p27(z) = S_0(z) XOR S_1(z) XOR S_2(z) XOR S_3(z) XOR S_4(z)`.
2. Column 28: `p28(z) = S_0(z) XOR p27(z + 1)`.
3. Column 29: `p29(z) = S_1(z) XOR p28(z)`.
4. Column 30: `p30(z) = S_2(z) XOR p29(z) XOR p27(z)`.
5. Column 31: `p31(z) = S_3(z) XOR p30(z)`.

**The points.** The points are `(x, y)` with odd whole numbers, times a
scale. Along each axis, the points are in runs of 4 kinds:
`x = 8a + 2k + 1`, where `a` is the cell and `k` (0 to 3) is the kind.
Two bits `(b0, b1)` select the kind: `k = 0, 1, 3, 2` for `2 × b0 + b1`
= 0, 1, 2, 3. Thus neighbours differ in one bit. A cell `(a, b)` holds 16
points, one of each pair of kinds.

The block has 1984 symbols. Symbol `s` takes bits `4s` to `4s + 3` of the
codeword: `(b0, b1)` of `x`, then `(b0, b1)` of `y`.

**The cells for `F` data bits a frame.** Let `free = F - 27`.

1. `fine = ceil((free - 80) / 16)` if `free > 80`, else 0.
   `rest = free - 16 × fine`.
2. `inner = max(floor(rest / 8) - 3, 0)`. `shell = rest - 8 × inner`.
3. `rings = 1` if `shell = 0`, else `ceil(1.2 × 2^(shell / 8))`.
4. List the cells `(a, b)` with `-H ≤ a, b < H`, with
   `H = ceil(sqrt(rings × 2^inner / π)) + 3` rounded down to an even
   number. Sort them by `(8a + 4)² + (8b + 4)²`, then by `a`, then by
   `b`. Keep the first `rings × 2^inner` cells. Ring `r` is cells
   `r × 2^inner` to `(r + 1) × 2^inner - 1`.
5. If `fine > 0`, each listed cell `(a, b)` is a tile of
   `2^fine × 2^fine` cells: `(a × 2^fine + i, b × 2^fine + j)` for `i`,
   `j` = 0 to `2^fine - 1`.
6. Scale the points to a mean power of 1. A tile's points along an axis
   are `across = 4 × 2^fine` odd numbers about the middle
   `2^fine × (8a + 4)`. The energy of a ring is the sum over its cells of
   `4^fine × ((8a + 4)² + (8b + 4)²) + 2 × (across² - 1) / 3`, divided by
   `2^inner`. Weight each ring by its use from the shell mapper, as in
   section 11.6.

**The bits of a block.** The block takes 6696 bits first: the data of
the codeword. Then each frame of 8 symbols takes `shell` bits: the
number of the frame. The shell mapper of section 11.6 changes it into 8
rings. Then each symbol of the frame takes, in order:

1. `inner` bits: the cell in its ring. The cell is listed cell
   `ring × 2^inner + inner`.
2. `2 × fine` bits: the place in the tile. The top `fine` bits are `i`
   and the low `fine` bits are `j`.

The data bits of a block are `248 × F`: 6696 bits of the code, then
`248 × (F - 27)` bits that select the cells.

How the receiver reads the code is the choice of the implementer. D-Modem
reads it with layered min-sum (40 turns, the least of the others times
0.8), then takes the nearest point of the kinds that the codeword gives.
D-Modem reads every block with noise 2 dB above the limit of `F / 8`
bits a symbol. D-Modem's receiver asks for this code when the line is
good for 104 data bits a frame (13 bits a symbol) or more. It uses a
gap of 3 dB, and the margin of 1.5 dB of section 11.7. If a codeword
does not meet its checks, the receiver tells the link layer that each
octet of the block is unknown. Thus each word of the block fails.

## 12. The compression of the stream

The link layer can compress the stream above the numbers of the DATA
frames. Thus the link layer numbers, sends again and puts in order the
compressed octets. Each direction has its own method.

| Bit | Method | Parameters |
|---|---|---|
| 0 | V.42bis | 2048 codewords, strings of up to 250 characters |
| 1 | V.44 | 2048 codewords, strings of up to 255 characters, a history of 6144 octets |
| 2 | LZ | Section 12.2 |

The better method is the one with the higher bit. Each direction uses the
best method that both modems have.

### 12.1 The agreement

Each modem keeps:

- `put`: the number of octets that it gave to the link layer.
- `got`: the number of octets that the link layer delivered to it.

The sequence:

1. Until a modem hears a SQUEEZE frame, it sends one each 0.25 s, for
   30 s from the start of the link layer at most. Then it stops. A far
   modem that does not answer gets the stream without compression.
2. When a modem first hears a SQUEEZE frame, it finds the best method in
   its own Can and the far Can. If there is one, the method of its stream
   starts at octet `put`. It sends a SQUEEZE frame with that Method and
   At.
3. From then on, the modem holds all that the DTE writes. It sends a
   SQUEEZE frame each 0.25 s until a SQUEEZE frame arrives with Heard
   equal to its At. Then it compresses what it held, gives it to the link
   layer, and compresses all that follows.
4. A SQUEEZE frame can arrive with an At, a Method with one bit, and a
   method that this modem has. When the first such frame arrives, the
   modem starts to decode at that octet of the far stream. If `got` is
   already more than At, the far stream is not readable. Then the modem
   sends a SQUEEZE frame with that At in Heard.
5. If a SQUEEZE frame has the At that this modem knows and Heard is all
   ones, the modem sends a SQUEEZE frame again.

A SQUEEZE frame is not sent again as a DATA frame is. Thus the frame of
rule 4 can be lost, and then the far modem holds its stream for all of
the call. D-Modem prevents this: when it sends the frame of step 3 again
and has nothing new to tell, it sends Heard all ones. The far modem then
sends its frame again (rule 5), with this modem's At in Heard.

A modem sends a SQUEEZE frame at once when it has new information, but
not two in 0.1 s.

Each write of the DTE is one block of the method: all of it can be read
as soon as it arrives. V.42bis and V.44 flush at the end of each write
(V.42bis 7.9, V.44 7.13).

If the far stream does not decode, the modem cannot read the octets
after the first bad octet, and it ends the call. The link layer has
already corrected the errors of the line, so this does not occur on a
good link.

### 12.2 LZ

LZ codes the stream as literals and matches against a history of the
last 262 144 octets. A match has 3 to 258 octets. A range coder codes each
bit with a probability that the two ends learn from the stream. This is
the method of LZMA, but not its format.

**Blocks.** Each write of the DTE is one or more blocks of 65 536 octets
at most. A block starts with a varint: 7 bits in each octet, the low bits
first, and bit 7 set on each octet but the last.

| Block | Octets |
|---|---|
| Stored | varint `n × 2`, then the `n` octets as they are |
| Coded | varint `n × 2 + 1`, varint `c`, then the `c` octets of the range coder |

`n` is the number of octets of the stream in the block. An encoder
stores a write of fewer than 24 octets. The model and the history
continue from each block to the next. After a stored block, the octet
before is the last octet of the block, and the state is "after a
literal".

**The range coder.** This is the range coder of LZMA. A probability is
the probability of a 0 in 2048ths, and starts at 1024. To code bit `b`
with probability `p`: `bound = (range >> 11) × p`. A 0 sets
`range = bound` and `p += (2048 - p) >> 5`. A 1 adds `bound` to `low`,
sets `range -= bound` and `p -= p >> 5`. When `range` is less than
2^24, the coder shifts out one octet and multiplies `range` by 256. A
direct bit halves `range`, and a 1 adds `range` to `low`. At the end of
a coded block, the encoder shifts out five octets. The first octet of
the coder's output is always 0, and the decoder ignores it.

A tree of `k` bits codes a number with its highest bit first. Node 1 is
the root, and the node after bit `b` at node `i` is `2i + b`.

**The model.**

| Probabilities | Number | Use |
|---|---|---|
| is_match | 2 | By state: 0 after a literal, 1 after a match |
| is_rep | 2 | By state |
| literal | 8 trees of 256 | By the top 3 bits of the octet before |
| len_choice | 2 | |
| len_low, len_mid | trees of 8 | Lengths 3 to 10, 11 to 18 |
| len_high | tree of 256 | Lengths 19 to 258 |
| dist_bits | 4 trees of 32 | By `min(k, 3)`, `k` the length minus 3 |
| dist_next | 32 | By the number of bits of the distance |
| dist_low | tree of 16 | The low 4 bits of a long distance |

At the start, the last distance `rep` is 1, the state is 0 and the
octet before is 0.

**A literal.** is_match[state] 0, then the octet in the tree
literal[octet before >> 5], 8 bits. The state becomes 0.

**A match.** is_match[state] 1, then is_rep[state]: 1 if the distance is
`rep`. Then the length: `k` = length minus 3.

| `k` | Bits |
|---|---|
| 0 to 7 | len_choice[0] 0, len_low 3 bits of `k` |
| 8 to 15 | len_choice[0] 1, len_choice[1] 0, len_mid 3 bits of `k - 8` |
| 16 to 255 | len_choice[0] 1, len_choice[1] 1, len_high 8 bits of `k - 16` |

If the distance `d` is not `rep`:

1. `bits` = the number of bits of `d`, in the tree dist_bits[min(k, 3)],
   5 bits.
2. If `bits` is 2 or more, the bit below the top bit, with
   dist_next[bits].
3. `left = bits - 2` bits remain. If `left` is more than 4, the high
   `left - 4` bits are direct bits, and the low 4 bits go in the tree
   dist_low. Else the `left` bits are direct bits.
4. `rep` becomes `d`.

The match copies `length` octets from `d` octets back, one at a time
(thus a match can overlap itself). The state becomes 1. These are
errors: a distance of 0, a distance more than the octets of the stream,
or a distance of 262 144 or more. A match past the end of the block, or
a block that reads more than 4 octets past its end, is also an error.

**An example.** Two writes, of the first 10 octets and of the rest of
"the line carries what the terminal wrote, and most of that is text. the
line carries what the terminal wrote. abcabcabcabcabcabc":

```text
14 74 68 65 20 6c 69 6e 65 20 63 ed 01 42 00 30 9e 3f ab ce d5 b3 59 d4
6d 9d 6e 13 cb c9 a7 32 1d 4b 73 79 86 41 61 cb 5d b3 01 5f 93 af ac 66
42 89 50 5e 1a 2f b6 8c 4a 82 39 73 c3 8f c0 61 3b 0a 54 c8 0a 54 54 1a
c0 cf 42 58 02 54 54 00
```

An encoder can choose its matches as it likes. The decoder gets the same
stream from each choice.
