# ES 201 970: technical details

This page gives the values of ES 201 970 V1.1.1 (2002-08) that are
important for a modem, and their use in D-Modem. For a summary, refer
to [ES 201 970](es201970.md). The clause numbers are the clause numbers
of ES 201 970.

## DC feed and line states

| Clause | Item | Value |
|---|---|---|
| 6.2.1 | Highest on-hook voltage | 78 V |
| 6.2.2 | Lowest on-hook voltage | 38 V |
| 6.3.1 | Loop current (0 Ω to 500 Ω) | 18 mA to 70 mA. 25 mA to 40 mA is recommended. |
| 6.3.2 | Breaks from the terminal | A break of 20 ms or less (current below 1 mA) has no effect |
| 7.1 | Not a seize | 3.0 mA or less, or a time of less than the value of the operator (10 ms or more) |
| 7.2 | Seize | 10.0 mA or more, for the time of the operator (150 ms at most) |
| 8.1 | Clear | The clear current is 0.5 mA at least below the seize current. A drop of less than 250 ms is not a clear. |

## Transmission

| Clause | Item | Value |
|---|---|---|
| 10.1 | Relative levels at 1020 Hz | Input +4 ± 2 dBr, output -11 ± 2 dBr. 0 dBr is on the digital side. |
| 10.2 | Frequency response | As in Q.552. A wide band is recommended for V.92 modems. |
| 10.3 | Coding law | A-law (G.711). Low bit rate coders on radio links can stop voice-band data. |
| 10.5 | Highest input level | The gain stays within ±0.5 dB up to +5.7 dBm (5 V peak to peak, the limit of TBR 21) |

## DTMF and other signals from the terminal

| Clause | Item | Value |
|---|---|---|
| 11 | DTMF that the exchange accepts | -5 dBV to -15 dBV, a twist of 6 dB at most, ±(1.5 % + 2 Hz), 40 ms or more for each tone and pause. Less than 20 ms is ignored. |
| 14.1 | Loop disconnect dialling | 8 to 12 pulses each second, break 50 % to 75 %, make current 18 mA at least, break current 2.5 mA at most, 240 ms at least between digits |
| 14.2 | Register recall | A break of 50 ms to 130 ms |
| 14.6 | End of call (K-break) | The network drops the loop current below 1 mA for 90 ms to 130 ms, or 250 ms to 300 ms (preferred) |

## Ring signal

| Clause | Item | Value |
|---|---|---|
| 12.1.1 | Frequency | 25 ± 2 Hz. Some terminals operate at 50 Hz. |
| 12.1.2 | Voltage | 100 V rms at most open circuit. 35 V rms at least into the load. |
| 12.1.2.2 | Ring without DC | DC voltage in the silent parts of the cadence |

## Supervisory tones – ES 201 970/2002 § 13

The level is -18 dBV to +6 dBV into ZR. The tolerances are ±10 % for
the cadences and ±1.5 % for the frequencies. The nominal values are:

| Tone | Cadence | Frequency |
|---|---|---|
| Dial tone | Continuous | 425 Hz |
| Ringing tone | 1 s on, 4 s off | 425 Hz |
| Busy tone | 0.5 s on, 0.5 s off | 425 Hz |
| Special dial tone | 0.5 s on, 0.05 s off | 425 Hz |
| Special information tone | 3 × 0.33 s on, then 1 s off | 950 Hz, 1400 Hz, 1800 Hz |
| Release tone | 0.25 s on, 0.25 s off | 425 Hz |
| Call waiting tone | 0.2 s on, 0.2 s off, 0.2 s on, 9 s off | 425 Hz |
| Congestion tone | 0.25 s on, 0.25 s off | 425 Hz |

## Optional functions

| Clause | Item |
|---|---|
| 14.3 | Meter pulses: 12 kHz or 16 kHz, 100 mV rms at least into 200 Ω, 100 ms on and 100 ms off |
| 14.4 | Caller ID and other display services: refer to EN 300 659 parts 1 and 2. SMS on the fixed network (ES 201 912) uses the same physical layer. |
| 14.5 | Polarity reversal: at the first ring signal, at the answer or at the end of the call |

## ES 201 970 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem). ES 201 970 is a
network standard. Thus, these rows tell whether D-Modem operates with
a network that obeys it.

| Clause | D-Modem | Status |
|---|---|---|
| 8.3, 14.6 End of call | The DAA reports the loss of loop current or a polarity reversal. The core goes on hook when the carrier stops (`S10`). | Not measured |
| 10.5 Levels | The data pumps transmit below the overload point of A-law | Obeys |
| 11 DTMF | Refer to [ES 201 235](es201235-details.md#es-201-235-in-d-modem) | Partly |
| 13 Dial tone | A filter at 425 Hz | Obeys |
| 13 Busy and congestion tones | 425 Hz is in the band of the busy tone detector. The cadences of the country record (`homolog_data.cpp`) and of E.180 (`dsp/tones.cpp`). | Not measured |
| 13 Special information tone | Not identified as a separate tone | Not applicable |
| 14.1 Loop disconnect dialling | Refer to [ES 201 187](es201187-details.md#es-201-187-in-d-modem) | Obeys (timing) |
| 14.2 Register recall | `AT!` with `S24`. `CTR21EUROPE` sets 70 ms. The default (USA) is 500 ms. | Obeys (with the European countries) |
| 14.3 Meter pulses | The DAA and the receive filters | Not measured |
| 14.4 Caller ID | `#CID` and `+VCID`, V.23 FSK and DTMF ([EN 300 659](https://www.etsi.org/deliver/etsi_en/300600_300699/30065901/01.03.01_60/en_30065901v010301p.pdf)) | Partly (a page for EN 300 659 is on the plan) |
