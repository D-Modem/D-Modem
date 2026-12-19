# EN 300 659: technical details

This page gives the signals, the timing and the codes of EN 300 659
(V1.3.1, 2001-01), and the compliance of D-Modem. For a summary, refer
to [EN 300 659](en300659.md). A clause number such as "1/6.1.2" is
clause 6.1.2 of part 1.

## The physical layer (1/5.3)

| Item | Value |
|---|---|
| Modulation | V.23 forward channel: 1300 Hz for 1 (mark), 2100 Hz for 0 (space), 1200 bit/s, simplex |
| Level | -14.5 dBV ± 2.5 dB into ZR |
| Purity | Other signals from 300 Hz to 3400 Hz: 30 dB below the tone |
| Characters | A start bit (0), 8 data bits (least significant bit first), a stop bit (1). After the checksum, 1 to 10 more mark bits. |
| End | The FSK stops after the last bit |

## The data link layer (1/5.2)

| Field | Content |
|---|---|
| Channel seizure | 300 bits, 0 and 1 in turn, 0 first, 1 last. Only on hook. |
| Mark signal | 180 ± 25 or 80 ± 25 mark bits |
| Message type | 1 octet (part 3, table 1) |
| Message length | 1 octet: the length of the presentation layer message (3 to 255) |
| Message | One or more parameters |
| Checksum | The two's complement of the modulo 256 sum of all octets from the message type to the end of the message |

There is no retransmission. The terminal discards a message with a bad
checksum.

## The timing (1/6)

| Method | Timing |
|---|---|
| During the ring signal (EN 300 659/2001 § 6.1.1) | The FSK starts 500 ms to 2000 ms after the end of the first ring pattern (T5). The second ring starts 200 ms or more after the FSK (T6). |
| Before the ring signal, DT-AS (6.1.2 a) | The FSK starts 45 ms to 500 ms after the DT-AS (T4). The first ring starts 200 ms to 500 ms after the FSK (T2). |
| Before the ring signal, RP-AS (6.1.2 b) | The FSK starts 500 ms to 800 ms after the RP-AS (T3). T2 as above. |
| Before the ring signal, line reversal and DT-AS (6.1.2 c) | 100 ms or more of silence after the reversal (T0). The FSK starts 45 ms or more after the DT-AS (T1), and 700 ms or less after the reversal (T7). T2 as above. |
| Without a ring signal (EN 300 659/2001 § 6.2) | The same alerting signals and times. The line goes back to its idle state 200 ms to 500 ms after the FSK (T8). |

The alerting signals (1/6.3):

| Signal | Characteristics |
|---|---|
| DT-AS | 2130 Hz and 2750 Hz ± 0.5 %, -16.0 dBV ± 3.5 dB for each tone, 3 dB of twist at most, 100 ± 10 ms |
| RP-AS | A ring pulse of 200 ms to 300 ms (up to 450 ms through a pair gain system) |

## DTMF caller ID (1/Annex B)

The exchange sends DTMF digits (ES 201 235) before the first ring or
between the first and the second ring:

| Start code | Content |
|---|---|
| `A` or `D` | The number of the caller |
| `D` | A redirecting number |
| `B` | An information value: `00` the number is not available, `01` the number is private |
| `C` | The end of the information |

Example: `A0123456789C`. The digits can come in any order. `C` always
ends them.

## The messages (3/5.2)

| Type | Message | Use |
|---|---|---|
| 0x80 | Call Set-up | The caller ID of an incoming call |
| 0x82 | Message Waiting Indicator | Messages in a voice mailbox |
| 0x86 | Advice of Charge | The charge of a call |
| 0x89 | Short Message Service | A short text message |
| 0xF1 to 0xFF | Network operator use | |

## The parameters (3/5.3)

| Type | Length | Parameter |
|---|---|---|
| 0x01 | 8 | Date and time (MMDDHHMM in ASCII digits) |
| 0x02 | up to 20 | Calling line identity (the number) |
| 0x03 | up to 20 | Called line identity |
| 0x04 | 1 | Reason for the absence of the number: `O` unavailable, `P` private |
| 0x07 | up to 50 | Calling party name |
| 0x08 | 1 | Reason for the absence of the name: `O` or `P` |
| 0x0B | 1 | Visual indicator (message waiting on or off) |
| 0x0D | 3 | Message identification |
| 0x0E | up to 20 | Last message CLI |
| 0x0F | 8 or 10 | Complementary date and time |
| 0x10 | up to 20 | Complementary calling line identity |
| 0x11 | 1 | Call type |
| 0x12 | up to 20 | First called line identity |
| 0x13 | 1 | Number of messages |
| 0x15 | 1 | Type of forwarded call |
| 0x16 | 1 | Type of calling user |
| 0x1A | up to 20 | Redirecting number |
| 0x20, 0x21 | 14 | Charge, additional charge |
| 0x23 | 6 | Duration of the call |
| 0x30, 0x31 | up to 20 | Network provider identity, carrier identity |
| 0x40 | up to 21 | Selection of terminal function |
| 0x50 | up to 253 | Display information |
| 0x55 | 1 | Service information |
| 0xE0 | 10 | Extension for network operator use |

The rules for the terminal (3/5.1.3): discard an unknown message, an
unknown parameter (keep the known parameters), and a second copy of a
parameter. Discard the message if it has two different values of one
parameter, or two parameters that cannot be together.

## EN 300 659 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| 1/5.3 V.23 FSK | A demodulator at 1300 Hz and 2100 Hz, and one at 1200 Hz and 2200 Hz for Bell 202 (`CidFsk` in `dsp/dsp_glue.cpp`) | Obeys |
| 1/5.2 Channel seizure and mark signal | The receiver waits for 10 mark bits, then a start bit. It does not need the channel seizure. | Obeys |
| 1/5.2 Message length | Up to 255 octets (`CID_MAX_MSG` 258) | Obeys |
| 1/5.2 Checksum | Checked. A message with a bad checksum is dropped. | Obeys |
| 1/6.1.1 During the ring signal | The receiver starts at the first ring pulse. It listens until 5 s after the last pulse of the first ring (`CID_MS`: the latest T5 of 2 s, and a message of 255 octets), or until the second ring starts. Test `Core.CallerIdAfterFirstRing`. | Obeys |
| 1/6.1.2 b RP-AS | The RP-AS is a ring pulse. The receiver starts at its first pulse. | Not measured |
| 1/6.1.2 c Line reversal and DT-AS | On a host that reports a line reversal, the receiver listens for 5 s (`CID_PRE_MS`) | Obeys |
| 1/6.1.2 a DT-AS alone | On a host that gives the audio of the idle line (`idle_audio()`), the receiver listens all the time, so it receives the message with no DT-AS detector. A host that gives no audio on hook cannot hear the DT-AS either; it must report a line reversal or a ring. | Obeys (hosts with the audio of the idle line) |
| 2 Off-hook data | Type II caller ID of North America (the CAS of 2130 Hz and 2750 Hz for 80 ms, then DTMF `A`) in voice mode. The off-hook method of part 2 is not tested. | Not measured |
| 1/Annex B DTMF caller ID | `A` or `D`, then the number. `B` and two digits for the reason: `00` not available, `01` private (`10` is also private, for networks that send it). `D` with two digits or fewer is also a reason. `C`, `#` or a pause of 0.5 s ends the information. | Obeys |
| 1/Annex B Segments in any order | Each start code starts a segment. The first number is reported. A second number (a redirecting number after `D`) is not reported. A reason is reported only if there is no number. | Obeys |
| 3/5.2 Call Set-up (0x80) | Received. `AT#CID=1` reports DATE, TIME, NMBR and NAME. Other `#CID` values report the message in hexadecimal. | Obeys |
| 3/5.2 Message Waiting Indicator (0x82), Advice of Charge (0x86), SMS (0x89) | Received. MWI gives `MWI = ON` or `MWI = OFF`, and `MSGS = <n>` when parameter 0x0B gives a number of messages. The SDMF MWI of GR-30 (0x06) gives the same. Advice of Charge and SMS give `MESG = <hex>`. Test `Core.CallerIdBeforeRing`. | Obeys |
| 3/5.3 Parameters 0x01, 0x02, 0x04, 0x07, 0x08 | Reported as fields | Obeys |
| 3/5.3 Other parameters | Skipped with their length (reported in the hexadecimal format) | Obeys |
| 3/5.1.3 Duplicate parameters | Each copy is reported | Not measured |
