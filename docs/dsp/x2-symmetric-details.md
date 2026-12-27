# Symmetric x2: specification

This page is the specification of symmetric x2 in D-Modem. It gives each
signal, each rule and each value that a modem must send and receive. For
a summary, refer to [Symmetric x2](x2-symmetric.md).

## 1. Scope

Symmetric x2 is the third x2 role of U.S. Robotics. The other two roles
are the client (an analogue modem) and the server (a digital modem). In
symmetric x2, the two modems are on digital lines. Each modem sends PCM
octets to the other modem, at the same rate in the two directions:
64000 bit/s, or 56000 bit/s on a line that changes the low bit of
some octets.

U.S. Robotics did not publish this protocol. Its I-modem (ISDN) and
Total Control products had it as an option (I-modem S58 bit 8, "Disable
symetric mode"; Total Control S76 bit 2). The RADIUS dictionary of the
NETServer calls the modulation `x2symmetric`.

### 1.1 Sources

All the data on this page come from the I-modem firmware `Ie030002.nac`
(SHA-256 `3f9a7aa8…be358`). The firmware ran in courier-emu, two
I-modems on one digital line, with `S54=0S58=48` at the two ends. These
calls connect at `64000/ARQ/x2/LAPM`. The research is in courier-emu:

- `docs/x2-symmetric-and-all-digital.md`: the S-registers, the roles and
  the data path.
- `docs/x2-v90-protocol-selection.md`, sections "The gate, in INFO0
  numbers" to "Before the gate": the startup, the frame and the octets
  on the line.
- `artifacts/x2-xc-pair-20261004`, `x2-scrambler-call-reset-20261004`,
  `x2-source-impairment-20261004` and `x2-pre-gate-20261004`: the
  recorded calls.

We read the DSP code of the I-modem again for this page (the joined
images 5, 11 and 10 of `Ie030002.nac`). The addresses in this page
(for example, `e33d`) are C5x program addresses in that program. They
are references for the reader. We copied no code. The cryan209/v90modem
project also has symmetric x2. It has no licence, and we did not use it.

### 1.2 Words

| Word | Meaning |
|---|---|
| originating end | the modem that dialled the call (the caller of V.8) |
| answering end | the modem that answered the call |
| octet | one G.711 octet on the line, 8000 each second, in each direction |
| word | the value that the DSP of the I-modem sends or receives for one octet. In the startup, the octet on the line is the word |
| source | the fixed sequence of the startup (section 4) |
| map | 7 bits of errors that the receiver of the source found (section 5.3) |
| mask | 7 bits of the rates that one end accepts (section 6.3) |
| frame | the capability frame of section 6 |

Bit 0 is the least significant bit. Values in `0x..` or in code font are
hexadecimal.

## 2. The call before the startup

### 2.1 Phase 1 (V.8)

V.8 is as for V.34. In the recorded call, the CM and the JM are the same
octets: `e0 c1 45 13 10 8d`. The modems do not use V.8 to select
symmetric x2. D-Modem sends its usual CM and JM for x2.

### 2.2 INFO0

The two ends send the INFO0 of V.34 (10.1.2.3/V.34). Symmetric x2 uses
these bits:

| INFO0 bit | V.34 meaning | Use in x2 |
|---|---|---|
| 18 | 3200 baud on the high carrier | must be 1 in the INFO0 of the remote end |
| 21 to 23 | maximum difference of symbol rates | bit 23 is 1: the end can do symmetric x2 |
| 24 | CME | 1: the end can be an x2 server |

The I-modem sends bits 12 to 28 as `11111111101111000` (bit 12 first).
That is: all symbol rates, power reduction (bit 20), a difference of 6
(bits 22 and 23), CME, and 1664-point constellations. If S58 disables the
server role, the I-modem clears bit 24. If S58 disables the symmetric
role, it clears bit 23.

### 2.3 The gate

After INFO0, each I-modem does these tests in this order (`95ae` to
`95c2`):

1. If bit 18 of the remote INFO0 is 0, x2 stops. The call is V.34.
2. If bit 23 of the remote INFO0 and bit 23 of the local INFO0 are both
   1, the call is symmetric x2 (`958f`, then `ead6`).
3. If bit 24 of the remote INFO0 and bit 24 of the local INFO0 are
   different, the call is asymmetric x2. It uses the 7-bit marker of the
   client (refer to [x2-details.md](x2-details.md)). If they are the
   same, the call is V.34.

The two ends apply the same rule to the same two INFO0s. Thus, they get
the same result.

### 2.4 Tones A and B

After INFO0, the originating end sends tone B (1200 Hz) and the answering
end sends tone A (2400 Hz), as in 11.2.1/V.34. In the recorded call:

| Time (s) | Originating end | Answering end |
|---|---|---|
| 4.75 to 4.87 | INFO0 | |
| 4.82 to 4.94 | | INFO0 |
| 4.87 to 5.21 | tone B | |
| 4.94 to 5.35 | | tone A |
| 5.21 to 5.70 | idle word `ff` | |
| 5.35 | | the source starts |

There are no phase reversals of tone A or tone B, and there is no line
probing. The answering end sends tone A for about 410 ms after its INFO0.
Then it sends the source. The originating end stops tone B about 270 ms
after it received the INFO0 of the answering end. Then it sends the idle
word until it starts its own source (section 4.2).

## 3. The octets in the startup

In the startup, each octet on the line is a word, with no change: no
scrambler, no bit reversal. In the recorded call, the line carries `7e`
1747 times, then 7 zeros, then `00 ff 01 fe 02 fd …`.

The receiver of the I-modem compares each received octet with the values
in this page directly. It ignores bit 0 in some states (section 5). Bit 0
of an octet is the bit that a T1 line with robbed-bit signalling can
change.

## 4. The source

### 4.1 What the source is

The source has three parts (`e33d`, `e348`, `e355`, `e35d`):

| Part | Octets |
|---|---|
| run | `7e`, 1747 times |
| zeros | `00`, 7 times |
| pairs | 128 pairs: `k`, then `ff - k`, for k = 0 to 127. That is `00 ff 01 fe … 7f 80` |

The source has 2010 octets (251.25 ms). After the last pair, the source
starts again at the run. It continues until the transmitter changes to
the frame (section 4.2).

### 4.2 Who sends the source, and when

| End | Transmitter | Change |
|---|---|---|
| answering | the source, at once after tone A | to the frame, when its receiver has received the 128 pairs of the originating end |
| originating | the idle word `ff` (`8bff`) | to the source, from its start, when its receiver has received the 128 pairs of the answering end |
| originating | the source | to the frame, when its receiver has received a good frame from the answering end (section 6.4) |

The change occurs at the next octet, also in the middle of the source.

Thus, the answering end sends first. The originating end listens, and
starts its source only when it has received all of the source of the
answering end. In the recorded call, the source of the originating end
starts 100 ms after the end of the source of the answering end.

## 5. The receiver of the source

### 5.1 States

The receiver has four states (`@65`). It examines each received octet
`r` one time.

| State | Octet | Action |
|---|---|---|
| run (`e571`) | `7e` | count 1 |
| | `7f` | count 1, and set the map bit of this phase |
| | other | start the run state again (section 5.2) |
| | 7th count | go to the zero state, count 0 |
| zero (`e594`) | `00` | count 1 |
| | `01` | count 1, and set the map bit of this phase |
| | `02` | count 1, and set map bit 6 |
| | `03` | count 1, set map bit 6, and set the map bit of this phase |
| | `7e` or `7f` | clear map bit 6. Set the count of zeros to 0 (and set the map bit of this phase for `7f`) |
| | other | clear map bit 6, then start the run state again |
| | 7th count | go to the first pair word, k = 0 |
| first pair word (`e440`) | `k` | go to the second pair word |
| | `k xor 1` | set the map bit of this phase, and go to the second pair word |
| | `02` when k = 0 | set map bit 6, and go to the second pair word |
| | other | start the run state again |
| second pair word (`e46b`) | `ff - k` | k = k + 1 |
| | `(ff - k) xor 1` | set the map bit of this phase, and k = k + 1 |
| | other | start the run state again |
| | k = 128 | the source is complete |

When the source is complete, the receiver goes to the frame (section
6.3). The transmitter changes as section 4.2 gives.

The receiver has no time limit of its own.

### 5.2 A new start of the run state

To start the run state again (`e580`), the receiver sets the map to 0,
sets the phase to 4 and sets the count to 0. The octet that caused the
new start is not counted.

At the start of the startup, the receiver is in the run state with the
same initial values.

### 5.3 The phase and the map

The phase is a counter from 0 to 5. The receiver adds 1 (modulo 6)
before it examines each octet, in all states. Thus, the first octet after
a new start has phase 5.

The map has 7 bits:

- Bits 0 to 5: bit p is set when an octet with phase p had an error in
  bit 0 only.
- Bit 6: an octet in the zero state was `02` or `03`, or the first pair
  word was `02` for `00`. That is, an error in bit 1.

The I-modem uses the map only to know if it is 0 (section 7). Bits 0 to
5 show the positions of robbed bits in a frame of 6 octets. A T1 line
robs bit 0 of one octet in each 6. The receiver accepts an error in bit 0
of each octet. An error in another bit starts the run state again.

In courier-emu, a test changed bit 0 of one octet in each 6 of the
source. The two ends connected at 56000 bit/s. A change in bit 1 stopped
x2, and the call was V.34.

## 6. The capability frame

### 6.1 The frame

Each end sends the frame again and again, from the time that section 4.2
gives. One frame is 12 octets (`e36e` to `e3d9`):

| Octet | Value |
|---|---|
| 0 | `ff` |
| 1, 2 | `81`, `81` (the start) |
| 3 (w0) | `01` |
| 4 (w1) | `01` (D-Modem: `03`, refer to section 7.3) |
| 5 (w2) | `((map << 1) & 7e) \| 1`: map bits 0 to 5 in octet bits 1 to 6 |
| 6 (w3) | the flags of section 6.2 |
| 7 (w4) | `((mask << 1) & 7e) \| 1`: mask bits 0 to 5 in octet bits 1 to 6 |
| 8 to 11 | the check value, 4 bits in each octet (section 6.5) |

The map and the mask are the values at the time that the transmitter
makes the octet.

### 6.2 The flags (w3)

| Bit | Value |
|---|---|
| 0 | 1 |
| 1 | 1 if the map is 0 |
| 2 | 1 if map bit 6 and mask bit 6 are both 1 |
| 3 | 1 if the map is 0 and the scrambler is enabled (section 8.3) |
| 4 to 7 | 0 |

### 6.3 The receiver of the frame

1. The receiver waits for 2 octets in sequence that are `80` or `81`. An
   octet with another value starts this wait again.
2. The next 5 octets are w0 to w4.
3. The next 4 octets are the check value: bits 1 to 4 of each octet, the
   least significant 4 bits first.
4. If the check value is good, the receiver uses the frame (section
   6.4). If not, it goes back to step 1.

### 6.4 The merge

With a good frame, the receiver does these steps (`e516` to `e526`):

1. Peer map = bits 1 to 6 of w2, with bit 6 = bit 2 of w3.
2. Map = map OR peer map.
3. Mask = mask AND (`40` × bit 1 of w3 + bits 1 to 6 of w4 shifted
   right by 1). Thus, mask bit 6 stays 1 only if the peer map was 0.
4. If bit 3 of w3 is 0, the scrambler is disabled.
5. The originating end changes its transmitter to the frame. The
   answering end changes its transmitter to the end sequence (section
   6.6).
6. The receiver waits for the end sequence of the peer (section 6.6).

Each end uses only the first good frame. The originating end sends
frames only after its merge. Thus, the answering end always gets a frame
that has the merged map of the two ends.

The I-modem does step 4 before it checks the check value. D-Modem does
step 4 only for a good frame.

The initial mask is `41`: bit 6 (64000 bit/s) and bit 0 (56000 bit/s).
The I-modem never sends another mask.

### 6.5 The check value

The check value is the CRC of X.25 (the polynomial
x^16 + x^12 + x^5 + 1, bits in reverse order, `8408`), with the start
value `ffff`. It covers octets w0 to w4, all 8 bits.

- The transmitter sends the complement of the CRC. Each check octet is
  `(nibble << 1) | 1`, with the least significant nibble first.
- The receiver puts the 4 nibbles together into 16 bits, the first nibble
  in the least significant place. It continues the CRC with the low byte,
  then the high byte. A good frame gives the residue `f0b8`.

The transmitter sets the CRC to `ffff` at octet 0 of each frame.

### 6.6 The end sequence

The end sequence is `ff 81 81 81 81` (`e3f9`).

- The answering end sends it once, after its merge. After the last
  `81`, its transmitter changes to data (section 8).
- The originating end sends frames until its receiver gets the end
  sequence of the answering end. Then it sends the end sequence once.
  After the last `81`, its transmitter changes to data.
- Each receiver waits for 4 octets in sequence that are `80` or `81`
  (`e548`). After the fourth, the receiver changes to data. An octet with
  another value starts the count again.

A frame has only 2 start octets in sequence. Thus, a frame cannot look
like the end sequence.

## 7. The rate

### 7.1 The two rates

| Rate | Word width | Mask | Scrambler |
|---|---|---|---|
| 64000 bit/s | 8 bits | `ff` | enabled |
| 56000 bit/s | 7 bits | `7f` | disabled |

At 56000 bit/s, bit 0 of each octet on the line is 0, and it carries no
data. Thus, robbed bits do not change the data.

### 7.2 The rule of the I-modem

Each end selects the rate when it changes to data (`e55f` to `e568` at
the originating end, `e404` to `e40e` at the answering end):

- If mask bit 6 is 1: 64000 bit/s.
- If not, and mask bit 0 is 1: 56000 bit/s.
- If not: there is no rate. The I-modem does not continue the startup.

From section 6.4, mask bit 6 is 1 only if the map in the frame of the
peer was 0. The answering end gets the merged map of the two ends. But
the originating end gets the map of the answering end only. Thus, there
is one case in which two I-modems select different rates: the
originating end received errors and the answering end did not. Then the
originating end selects 64000 bit/s with the scrambler, and the
answering end selects 56000 bit/s without it. The data mode cannot
operate. We did not see this case in a call. It comes from the code.

The courier-emu tests changed the octets in the two directions. Thus,
they did not show this case.

### 7.3 The rule of D-Modem

D-Modem selects the rate that the peer selects:

- **Originating end**: 64000 bit/s if its merged map is 0, else 56000
  bit/s. An I-modem at the answering end selects with the same map, from
  the frames of D-Modem.
- **Answering end, peer is an I-modem**: 64000 bit/s if its own map is 0,
  else 56000 bit/s. The I-modem at the originating end selects with this
  map, from the first frame of D-Modem. For this rule, D-Modem uses mask
  bit 6 from before the merge. The frame of the I-modem has the merged
  map, but the I-modem does not use that map for its rate.
- **Answering end, peer is D-Modem**: 64000 bit/s if its merged map is 0,
  else 56000 bit/s. That is the rule of the D-Modem at the originating
  end.

To tell D-Modem from an I-modem, D-Modem sends w1 = `03`. The I-modem
sends `01`. The I-modem does not use w0 or w1 for a decision (it puts
them only into the check value). Thus, `03` does not change the I-modem.

If mask bit 0 of the peer is 0 and the rule gives 56000 bit/s, D-Modem
stops the call.

Thus, D-Modem and the peer always select the same rate. But if the peer
is an I-modem at the originating end, and only the originating end
received errors, the two ends select 64000 bit/s. Then the data to the
originating end has errors. D-Modem cannot prevent this, because the
I-modem uses only the first frame of D-Modem.

The scrambler is enabled at 64000 bit/s and disabled at 56000 bit/s. Bit
3 of w3 agrees with this rule. In all the cases in which two I-modems
agree, this is also what the I-modem does.

## 8. Data mode

### 8.1 Transmitter

For each octet, the transmitter does these steps (`e97e`):

1. Take the next `width` data bits (8 or 7). The first bit goes into bit
   0 of the word.
2. If the scrambler is enabled, scramble the `width` bits (section 8.3),
   bit 0 first.
3. Reverse the 8 bits of the word: bit 0 goes to bit 7, bit 7 goes to
   bit 0.
4. Send the result as the octet on the line.

### 8.2 Receiver

For each octet, the receiver does the inverse (`e992`): reverse the 8
bits, keep the low `width` bits, descramble them if the scrambler is
enabled, and give them to the link, bit 0 first.

The data bits are the bits of the link (V.42 LAPM, with its flags and
its zero bits), in the order of transmission. In the I-modem, the DSP
makes the HDLC frames itself. It puts the bits into octets with the first
bit in bit 0, and the transmitter takes them in the same order.

### 8.3 The scrambler

The scrambler is the GPC scrambler of V.34 (7.1/V.34, the polynomial of
the calling modem, 1 + x^-18 + x^-23), one bit at a time, bit 0 of the
word first:

```text
s[n] = u[n] XOR s[n-18] XOR s[n-23]
```

The descrambler uses the received bits in its history. The two ends use
GPC in the two directions. Each end sets its transmit history and its
receive history to 0 when it changes to data. A call between two
I-modems in courier-emu confirmed this recurrence on 12033 consecutive
octets.

### 8.4 The connection

When the transmitter and the receiver are both in data, the modem
reports `CONNECT 64000` or `CONNECT 56000`, the same rate in the two
directions. The I-modem reports `64000/ARQ/x2/LAPM`.

## 9. The line

### 9.1 The law and the octets

The startup and the data use the octets on the line directly. All 256
octet values occur. Thus, the path between the two modems must carry each
octet with no change. The path must have no transcoding between µ-law
and A-law, no digital pad and no echo canceller. A T1 line with robbed
bits is permitted: the startup finds it, and the rate is then 56000
bit/s.

The I-modem used µ-law. Its S58 bit 4 forces A-law for the asymmetric
role. We do not know what A-law changes in the symmetric role. D-Modem
uses the same octets on an A-law line, with no change. This is not
tested against an I-modem.

### 9.2 The 16-bit audio of D-Modem

The pumps of D-Modem send and receive 16-bit linear values. The front
ends change them to G.711 octets and back. µ-law has two octets for the
value 0: `ff` (+0) and `7f` (−0). Before this change, both octets became
the linear value 0, and 0 became `ff`. Thus, `7f` did not get through,
and about one octet in 256 of the data had an error.

Now, `dsp/g711.h` changes `7f` to −1, and −1 to `7f`. All 256 µ-law
octets now go through the linear audio with no change. A-law did not
have this problem.

A path outside D-Modem (for example, a PBX that changes the call to
linear audio) can have the same problem. On such a path, symmetric x2 at
64000 bit/s gets errors.

## 10. D-Modem

### 10.1 When D-Modem uses symmetric x2

Symmetric x2 needs `AT+MS=X2` and a digital line at 8000 samples a
second (a SIP call, ISDN, or a PBX module). `DSP_X2S=0` disables it.

| End | What D-Modem does |
|---|---|
| answering | The x2 server. Its INFO0 has bits 23 and 24, as the I-modem's. If the INFO0 of the caller has bits 18 and 23, the call is symmetric x2. Else the server continues as before |
| originating | The x2 client, on a digital line. Its INFO0 has bit 23 (a difference of 6) and power reduction, and not bit 24. It continues as a V.34 caller. If the answering end sends the source in place of the phase reversal of tone A, the call is symmetric x2 |

The originating end does not decide at INFO0. The INFO0 of an x2 server
that has no symmetric role also has bit 23. Examples are an older
D-Modem, or the server of libv90modem. It waits to see what the
answering end sends.

Because D-Modem does not send bit 24 as the originating end, an I-modem
with the symmetric role disabled sees different bits 24 at the gate.
Then it starts asymmetric x2, and D-Modem is its client.

### 10.2 Timing

- The answering end sends tone A for 400 ms after the end of its INFO0.
  Then it sends the source.
- The originating end sends tone B as a V.34 caller does, and examines
  the received octets with the receiver of section 5 at the same time.
  When that receiver has found the run and the 7 zeros, it stops tone B
  and sends the idle word. A run of `7e` alone is not sufficient,
  because a quiet line can also give `7e`. Then it continues as section 4.2 gives.

### 10.3 Time limits and failures

The I-modem has no time limit in the startup. D-Modem uses these limits:

| Condition | Result |
|---|---|
| answering end: no run and zeros from the originating end 3 s after the start of the source | back to V.34 (section 10.4) |
| no data mode 4 s after the start of the source (answering end) or of the run (originating end) | back to V.34 |
| no rate (section 7.3) | back to V.34 |
| at 64000 bit/s, the same octet received for 1 s | the call stops (the peer is not there) |

The first condition occurs when the originating end sets bit 23 but does
not have the symmetric mode. Such an end continues as a V.34 caller. It
waits for the phase reversal of tone A, which does not come.

A normal startup takes less than 1 s, and the delay of the line adds to
this time. The 4 s limit is about four times the time of a
startup on a line with a delay of 0.5 s.

### 10.4 Back to V.34

When the startup fails before the data mode, D-Modem goes back to phase
2 of V.34:

1. It stops the startup and does not offer symmetric x2 again in this
   call. Its INFO0 does not have bit 23.
2. It sends its INFO0 again, then tone A (answering end) or tone B
   (originating end). This is the recovery of phase 2 (11.2.2.1.1 and
   11.2.2.2.1/V.34).
3. The time limit of the handshake starts again, with the value of a
   retrain (30 s).

A peer in phase 2 of V.34 receives the INFO0 again and sends its own
INFO0 again. A peer that is still in the startup also goes back to V.34
at its own limit. Then the two ends do phase 2 again. The call continues
as asymmetric x2 if one end is an x2 server and the other end is an x2
client. Otherwise, the call continues as V.34.

When one end has no rate, it sends no frame. Thus, the other end waits
until its 4 s limit.

In courier-emu, an I-modem went back to V.34 when it could not receive
the source. We do not know how it does this. Thus, we do not know if an
I-modem takes the INFO0 of step 2.

D-Modem does not retrain or renegotiate in the data mode of symmetric
x2. The I-modem
code for it is not known.

### 10.5 Code

- `dsp/x2s.h`, `dsp/x2s.cpp`: the startup, the rate rule and the data
  mode (`X2Sym`), on octets.
- `dsp/dp_v34.cpp`: the INFO0 bits, the gate, the timing of section 10.2,
  and the state `X2S_RUN`, in which `X2Sym` runs on the 8000 Hz samples.
- `dsp/g711.h`: the µ-law −0 (section 9.2).

### 10.6 Tests

- `x2s_test`: two `X2Sym` back to back. The startup, the two rates, the
  map and the merge, the check value, the rule of section 7.3 against a
  model of the I-modem rule, and data in the two directions.
- `g711_test`: all 256 µ-law octets through the linear values.
- `interop_test` (label `open`), two D-Modems with `AT+MS=X2` on
  netsim:
  - `open_digital_x2s`: a clean line. The two ends use 64000 bit/s.
  - `open_digital_x2s_rbs`: robbed bits to the caller only. The two ends
    use 56000 bit/s.
  - `open_digital_x2s_off`: `DSP_X2S=0` at the answering end. The call
    is asymmetric x2.
  - `open_digital_x2s_norate`: robbed bits to the caller, and no 56000
    bit/s in the mask of the answering end (`DSP_X2S_MASK=0`). The two
    ends have no rate. They go back to V.34, and the call is asymmetric
    x2.
  - `open_digital_x2s_nohunt`: the caller sets bit 23, but it does not
    look for the source (`DSP_X2S_HUNT=0`). The answering end goes back
    to V.34 after 3 s, and the call is asymmetric x2.

`DSP_X2S_MASK` and `DSP_X2S_HUNT` are for tests only.

## 11. What is not known

- The function of the tones A and B before the source, and the exact
  time at which the I-modem stops them.
- How the I-modem goes back to V.34 when the startup fails, and if it
  takes the recovery of section 10.4.
- A retrain or a rate change in data mode.
- Symmetric x2 on A-law lines.
- The meaning of the V.8 octets `13` and `8d` in the CM and JM of the
  I-modem (the Courier sends `10` and `0d`).
