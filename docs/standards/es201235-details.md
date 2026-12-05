# ES 201 235: technical details

This page gives the limits of ES 201 235 and the compliance of
D-Modem. For a summary, refer to [ES 201 235](es201235.md). A clause
number such as "2/4.2.2" is clause 4.2.2 of part 2.

## The codes (part 1)

| Low group (Hz) | 1209 Hz | 1336 Hz | 1477 Hz | 1633 Hz |
|---|---|---|---|---|
| 697 | 1 | 2 | 3 | A |
| 770 | 4 | 5 | 6 | B |
| 852 | 7 | 8 | 9 | C |
| 941 | `*` | 0 | `#` | D |

## The transmitter (part 2)

| Clause | Item | Limit |
|---|---|---|
| 2/4.2.1 | Frequencies | ±1.5 % (Q.23 permits ±1.8 %) |
| 2/4.2.2 | Levels, analogue | High group -9.0 dBV (+2.0 dB, -2.5 dB), low group -11.0 dBV (+2.5 dB, -2.0 dB), into ZR. The high tone is 1 dB to 4 dB above the low tone. |
| 2/4.2.2 | Levels, digital | High group -4.0 dBm0 ±1 dB, low group -6.0 dBm0 ±1 dB. For caller ID and similar uses, up to 0 dBm0. |
| 2/4.2.3 | Distortion | From 250 Hz to 4300 Hz: all other components together 20 dB below the low tone. Each component: -35 dBV to 20 kHz, -40 dBV to 200 kHz, -60 dBV to 30 MHz. |
| 2/4.2.4.1 | Tone time | 65 ms at least (from 90 % to 90 % of the steady level). A note: 75 ms at most for caller ID and direct dialling in. |
| 2/4.2.4.2 | Pause time | 65 ms at least (from 10 % to 10 %). A note: 75 ms at most for caller ID and direct dialling in. |
| 2/4.2.4.3 | Rise time | Each tone within 1 dB of its steady level within 7 ms |
| 2/4.3.2 | With a dial tone | The distortion limits apply also with a dial tone of 425 Hz at -10 dBV on the line |

## The receivers (parts 3 and 4)

| Item | Part 3 (network), analogue | Part 3, digital | Part 4 (terminal), analogue | Part 4, digital |
|---|---|---|---|---|
| Frequency tolerance | ±(1.5 % + 2 Hz) | ±(1.5 % + 2 Hz) | ±(1.5 % + 2 Hz) | ±(1.5 % + 2 Hz) |
| Level of each tone: must operate | -28 dBV to -3 dBV | -28 dBm0 to -4 dBm0 | -43 dBV to -3 dBV | -35 dBm0 to -4 dBm0 |
| Level of each tone: must not operate | below -36 dBV | below -36 dBm0 | below -48 dBV | below -40 dBm0 |
| Twist: must operate | up to 6 dB | up to 6 dB | up to 10 dB | up to 6 dB |
| Other signals near the dial tone | 300 Hz to 500 Hz: -5 dBV | 300 Hz to 500 Hz: -5 dBm0 | 300 Hz to 480 Hz: -43 dBV | 300 Hz to 480 Hz: -31 dBm0 |
| Other signals in the band | 20 dB below the low tone | 20 dB below the low tone | 20 dB below the low tone | 20 dB below the low tone |

The twist is in the two directions: the high tone can be above or
below the low tone.

The time rules are the same in parts 3 and 4 (4.2.2):

| Condition | Result |
|---|---|
| A valid signal for more than 40 ms, after more than 40 ms without a valid signal | The receiver must report the digit |
| A valid signal for 20 ms to 40 ms | The receiver can report the digit |
| A valid signal for less than 20 ms | The receiver must not report the digit |
| A break of less than 20 ms in a digit | The receiver must not end the digit |
| A break of more than 40 ms | The receiver must end the digit |

Speech immunity (4.3): 46 false digits at most in 100 hours of speech
at -13 dBV (or -13 dBm0).

## ES 201 235 in D-Modem

D-Modem has one transmitter and one receiver in software
(`dsp/dsp_util.cpp`). The same code operates on an analogue line
(through a DAA) and on a digital line (SIP, ISDN). 0 dBm0 is a sine
wave with an RMS of 16024 (`core/modem.cpp`). The status values are
the same as on the [TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 2/4.2.1 Frequencies | The exact frequencies | Obeys |
| 2/4.2.2 Twist | The high tone is 2 dB above the low tone (`amp_hi` 7550, `amp_lo` 6000) | Obeys |
| 2/4.2.2 Levels, digital | High tone -9.5 dBm0, low tone -11.5 dBm0. The nominal values are -4 dBm0 and -6 dBm0 ±1 dB. | Does not obey (5.5 dB low) |
| 2/4.2.2 Levels, analogue | The level in dBV depends on the gain of the DAA | Not measured |
| 2/4.2.3 Distortion | Two sine waves from oscillators | Obeys |
| 2/4.2.4 Tone and pause times | `S11` (default 100 ms; 41 ms to 255 ms) for dialling. `+VTS` uses its own times. | Obeys |
| 2/4.2.4.3 Rise time | The tones start at full level | Obeys |
| 3/4.2, 4/4.2 Frequency tolerance | Goertzel filters on blocks of 205 samples at 8000 Hz (bins 39 Hz apart). The strongest tone of each group must be 6 dB above the other tones of its group. | Not measured |
| 4/4.2.1.3 Twist | The high tone can be 8 dB below to 4 dB above the low tone. Part 4 requires 6 dB in the two directions. | Does not obey (a high tone 4 dB to 6 dB above the low tone is rejected) |
| 4/4.2.1.4 Lowest level | The receiver ignores a block below -44 dBm0 (all of its energy). Thus, a digit with each tone from -40 dBm0 down to about -47 dBm0 can operate the receiver. Part 4 requires no digit below -40 dBm0. | Does not obey |
| 4/4.2.1.3 Must operate, -35 dBm0 | Above the floor of the receiver | Obeys |
| 4/4.2.2 Shortest digit | A digit is on after two blocks of 25.6 ms in a row (51.2 ms). A tone of 41 ms to about 75 ms can start in the middle of a block. Then the receiver can miss it. | Does not obey (not tested) |
| 4/4.2.2 Shorter than 20 ms | Two blocks are necessary | Obeys |
| 4/4.2.2 Breaks in a digit | One block without the digit (25.6 ms) ends it. A break of 20 ms or less can end a digit if it is in the middle of a block. | Not measured |
| 4/4.3 Speech immunity | 70 % of the block energy must be in the two tones | Not measured |

Contact ID uses the same receiver with blocks of 16 ms
(`dsp/dp_contactid.cpp`).
