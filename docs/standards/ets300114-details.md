# ETS 300 114: technical details

This page gives the requirements of ETS 300 114 (May 1996) and the
compliance of D-Modem. For a summary, refer to
[ETS 300 114](ets300114.md). The clause numbers are the clause numbers
of ETS 300 114.

## Category I – ETS 300 114/1996 § 4

| Clause | Requirement |
|---|---|
| 4.2 | The modem obeys the PSTN access rules of ETS 300 001 |
| 4.3.1 | The manufacturer gives: the type of equipment, the category, the countries, the modes (carrier modes, automatic answer, automatic call, loop 3, special functions), the transmit level, the lowest receive level, the power supply and the environment |
| 4.3.2 | The instructions for use give the modes that have only Category I approval and the national restrictions |

## The start of a call – ETS 300 114/1996 § 5.2

| Clause | Item | Requirement |
|---|---|---|
| 5.2.1.1 | Calling tone | Optional. 1300 Hz. A V.21 modem can use 980 Hz. A multi-mode modem uses 1300 Hz. |
| 5.2.1.2 | Answer tone detection | After 2078 Hz to 2122 Hz, the calling modem does not set circuit 107 ON until a break of 55 ms or more in the tone, or a valid carrier |
| 5.2.2 | Answer sequence | Silence for 1.8 s at least after off hook. Then 2100 ± 15 Hz for 3.3 ± 0.7 s (if no calling station response). Then 75 ± 20 ms of silence, then circuit 107 ON. Phase reversals each 450 ± 25 ms disable echo cancellers. |

## Test loops – ETS 300 114/1996 § 5.3

| Clause | Loop | Function |
|---|---|---|
| 5.3.2 | Loop 2 (remote digital loop) | The remote modem sends the received data back. For duplex modems only. |
| 5.3.3 | Loop 3 (local analogue loop) | The modem connects its transmitter to its receiver. The loop includes as much of the signal circuits as possible. |

## Carrier detector – ETS 300 114/1996 § 5.4

Measured into 600 Ω:

| Level of a valid line signal | Result |
|---|---|
| Above -43 dBm | The modem connects and sets circuit 109 ON |
| Below -48 dBm | The modem does not connect. Circuit 109 stays OFF. |
| Hysteresis | The ON threshold is 2 dB at least above the OFF threshold |

## Start-stop characters – ETS 300 114/1996 § 5.5

| Clause | Item | Requirement |
|---|---|---|
| 5.5.1 | Formats | 8, 9, 10 or 11 bits for each character (one or more) |
| 5.5.2.1 | Speed of the DTE | Basic range +1 % to -2.5 %. Extended range +2.3 % to -2.5 %. |
| 5.5.2.3.1 | Transmitter | Deletes stop elements for an over-speed DTE (1 in 8 characters at most in the basic range, 1 in 4 in the extended range). Adds stop elements for an under-speed DTE. |
| 5.5.2.3.2 | Receiver | Adds the deleted stop elements again. The stop elements to the DTE are 15.7 % shorter at most (28.2 % in the extended range). The start and data elements are within 6.5 % of the nominal element length. |
| 5.5.2.3.3 | Break | M to 2M + 3 bits of start polarity from the DTE go to the line as 2M + 3 bits (M is the bits of a character). 2M + 3 or more received bits of start polarity go to the DTE. |

## Performance (5.6, Annex B.6, Annex C)

The modem must have a percentage of error-free seconds that the
standard for its modem type gives. The tests use these lines:

| Test line | Meaning |
|---|---|
| 1 (ETS 300 114/1996 § C.3) | A bad connection: two local line simulators and a trunk simulator, with insertion loss, white noise, frequency offset and phase roll, phase jitter, echo and harmonic distortion |
| 2 (ETS 300 114/1996 § C.4) | An average local connection: the same impairments at lower values, with a noise floor |
| 3 (ETS 300 114/1996 § C.5) | A third connection for other tests |

Some countries have metering pulses on the line (ETS 300 114/1996 § 5.6.2). The modem must
keep 95 % error-free seconds with them:

| Country | Frequency | Level, source, load |
|---|---|---|
| Austria | 12 kHz | +10 dBV, 200 Ω, 200 Ω |
| Cyprus | 16 kHz | Not given |
| Germany | 16 kHz | +22 dBm, 0 Ω, 200 Ω |
| Spain | 12 kHz | +9 dBm, 0 Ω, 200 Ω |
| Switzerland | Not given | Not given |
| The other countries in the table | No requirement | |

## ETS 300 114 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 4.3 Information | The list of modes and countries is in `docs/features.md` and `AT+GCI=?`. There is no document with the format of Annex E. | Does not obey (no Annex E form) |
| 5.2.1.1 Calling tone | 1300 Hz, 0.6 s ON in each 2.5 s (`dsp/dp_callprog.cpp`) | Obeys |
| 5.2.1.2 Answer tone detection | Call progress finds 300 ms of 2100 Hz. The data pump starts after the tone (V.25), or after ANSam (V.8). | Obeys |
| 5.2.2 Answer sequence | `S92` (default 2 s) and 200 ms of silence, 3.3 s of 2100 Hz, 75 ms of silence (`dsp/dsp.h`). Phase reversals each 450 ms in ANSam. | Obeys |
| 5.2.2 Answer sequence with `S92=0` | 10 ms and 200 ms of silence: less than 1.8 s | Obeys if `S92` is 2 (the default) |
| 5.3.2 Loop 2 | `AT&T3`, `AT&T6`, `AT&T7`, `+TRDL` in `core/v54.cpp` | Obeys |
| 5.3.3 Loop 3 | `AT&T1` and `AT&T8`, on a 4-wire leased line only. Not on a PSTN call. | Does not obey (no loop 3 on the PSTN) |
| 5.4 Carrier detector | -43.4 dBm0 ON, -47.9 dBm0 OFF in the start-up detector (`dsp/dsp.h`): 4.5 dB of hysteresis. dBm0 is dBm on a line only if the DAA has a gain of 0 dB. | Not measured |
| 5.5.1 Formats | 10 bits only (start bit, 8 data bits, stop bit) in `Async` (`link/hdlc.h`) | Obeys (one format is sufficient) |
| 5.5.2 Speed of the DTE | The DTE is a PTY or a socket. It sends octets, not bits. Thus, there is no over-speed from the DTE. | Not applicable |
| 5.5.2.3.2 Deleted stop elements from the remote modem | The receiver of `Async` takes a space in the place of a stop element as the start element of the next character (`take_char()` in `link/hdlc.cpp`, tests `Link.AsyncDeletedStopBits`, `Link.AsyncDeletedStopBitsExtended` and `Link.AsyncDeletedStopBitsEveryOther`: 1 stop bit deleted in 8, in 4, and in 2 with an extra stop bit after it) | Obeys |
| 5.5.2.3.3 Break | A break from the DTE through a PTY is not sent to the line | Does not obey (no break signal) |
| 5.6 Performance | The line simulator (`dsp/test/line_impair.h`, `dsp/test/netsim.cpp`) does not have the test lines of Annex C | Does not obey (no test lines yet) |
| 5.6.2 Metering pulses | The DAA and the filters of the data pumps. No test. | Not measured |
