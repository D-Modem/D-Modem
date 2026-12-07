# TBR 21: technical details

This page gives the limits of TBR 21 (January 1998) and the compliance
of D-Modem with each limit. For a summary, refer to [TBR 21](tbr21.md).
The clause numbers are the clause numbers of TBR 21.

## Terms

| Term | Meaning |
|---|---|
| TE | Terminal equipment: the modem |
| NTP | Network termination point: the socket of the line |
| ZR | The reference impedance: 270 Ω in series with (750 Ω parallel to 150 nF) |
| Quiescent state | On hook |
| Loop state | Off hook |
| dBV | The level in decibels relative to 1 V rms. 0 dBV across 600 Ω is +2.2 dBm. |

The test feed is 50 V DC through a resistor. The resistor is from 230 Ω
to 3200 Ω, as each test specifies. The modem must obey each rule with
the two polarities of the line (TBR 21/1998 § 4.3.1).

## The on-hook state – TBR 21/1998 § 4.4, 4.5

| Clause | Item | Limit |
|---|---|---|
| 4.4.1 | DC resistance | The current at 25 V, 50 V and 100 V DC is not more than the current through 1 MΩ, 30 s after the voltage starts |
| 4.4.2.1 | Impedance to the ring signal | 4 kΩ at least at 25 Hz and 50 Hz, at 30 V rms |
| 4.4.2.2 | Current at the start of a ring signal | 25 mA at most after 1 ms, 10 mA at most after 6 ms |
| 4.4.2.3 | DC current during the ring signal | Less than 0.6 mA (90 V rms at 25 Hz or 50 Hz on 60 V DC) |
| 4.4.3 | Balance about earth (LCL), if the modem has an earth | 40 dB from 50 Hz to 600 Hz, 46 dB from 600 Hz to 3400 Hz |
| 4.4.4 | Resistance to earth | 10 MΩ at least at 100 V DC |
| 4.5 | Ring detector | Must operate with 30 V rms at 25 Hz and 50 Hz, 1 s ON and 5 s OFF, on 50 V DC |

## The change to off hook – TBR 21/1998 § 4.6

| Clause | Item | Limit |
|---|---|---|
| 4.6.1 | A break in the loop during the call attempt | After a 400 ms break, the current must be more than 12.8 mA within 20 ms. From 20 ms to 100 ms, the current is below 12.8 mA for 7 ms at most. |
| 4.6.2 | Loop current | With 3.2 kΩ: more than 13.1 mA within 30 ms. With 230 Ω: more than 49.6 mA within 20 ms. The current then stays above the limit until 1.2 s. |

## The off-hook state – TBR 21/1998 § 4.7

These rules apply 1.2 s after off hook, with a feed of 50 V through
230 Ω to 3200 Ω.

| Clause | Item | Limit |
|---|---|---|
| 4.7.1 | DC voltage and current | Not above the line through these points: 9 V at 0 mA and 20 mA, 14.5 V at 42 mA, 40 V at 50 mA and 60 mA |
| 4.7.2 | Impedance | Return loss against ZR: 8 dB at least from 300 Hz to 4000 Hz, 6 dB at least from 200 Hz to 300 Hz. From 200 Hz to 300 Hz, the inductive part is +j500 Ω at most. |
| 4.7.3.1 | Mean transmit level | -9.7 dBV at most from 200 Hz to 3800 Hz, as a mean over 1 minute, into ZR. DTMF is not included. |
| 4.7.3.2 | Peak voltage | 5.0 V peak to peak at most, from 200 Hz to 3800 Hz |
| 4.7.3.3 | Level in a 10 Hz band | -33.7 dBV at 30 Hz, -10.7 dBV at 100 Hz, -6.7 dBV from 200 Hz to 3800 Hz, -10.7 dBV at 3.9 kHz, -16.7 dBV at 4.0 kHz, -44.7 dBV at 4.3 kHz |
| 4.7.3.4 | Level above 4.3 kHz | -40 dBV to -44 dBV from 4.3 kHz to 5.1 kHz, -44 dBV to 8.9 kHz, -58.5 dBV from 11 kHz to 200 kHz (300 Hz and 1 kHz bands). During DTMF: -35.7 dBV for each component to 20 kHz, -40.7 dBV to 200 kHz. |
| 4.7.4 | Balance about earth (LCL and OSB), if the modem has an earth | 40 dB from 50 Hz to 600 Hz, 46 dB from 600 Hz to 3400 Hz, 40 dB from 3400 Hz to 3800 Hz |
| 4.7.5 | Resistance to earth | 1 MΩ at least at 100 V DC |

## The call attempt – TBR 21/1998 § 4.8

| Clause | Item | Limit |
|---|---|---|
| 4.8.1.1 | Blind dialling | The first digit starts 2.7 s at least and 8 s at most after off hook. A user setting can be lower, if 2.7 s is one of the values. |
| 4.8.1.2 | Dialling after a dial tone | The first digit starts within 8 s after the dial tone starts. The dial tone is one tone from 300 Hz to 500 Hz, from -35.7 dBV to -0.7 dBV, continuous or in the cadence 200 ms ON, 200 ms OFF, 600 ms ON, 1000 ms OFF. |
| 4.8.2.1 | DTMF frequencies | 697, 770, 852 and 941 Hz, and 1209, 1336, 1477 and 1633 Hz, ±1.5 % |
| 4.8.2.2.1 | DTMF levels | High group -9.0 dBV (+2.0 dB, -2.5 dB). Low group -11.0 dBV (+2.5 dB, -2.0 dB). |
| 4.8.2.2.2 | DTMF twist | The high tone is 1 dB to 4 dB above the low tone |
| 4.8.2.3 | DTMF distortion | All other components from 250 Hz to 4300 Hz: 20 dB at least below the low tone |
| 4.8.2.4 | DTMF tone time | A setting of 65 ms or more must be available. (A note: 90 ms at most for some network services.) |
| 4.8.2.5 | DTMF pause time | A setting of 65 ms or more must be available |
| 4.8.3 | Repeated call attempts | 5 s at least from the end of an attempt (on hook) to the next automatic attempt. 15 repeat attempts at most in one sequence. |

## The change to on hook – TBR 21/1998 § 4.9

With a feed of 50 V through 2050 Ω, the current goes below 0.5 mA
within 200 ms. Before an automatic new call, the current stays below
0.5 mA for 1.5 s more (transients of 20 ms in total are permitted).

## TBR 21 in D-Modem

The status values are:

- **Obeys**: D-Modem obeys the rule.
- **Does not obey**: D-Modem does not obey the rule. The plan in the
  project files has the fix.
- **Hardware**: the DAA and the line interface control the rule. The
  software has no effect.
- **Not measured**: the rule depends on the gain of the DAA. Nobody
  measured it on a real line interface.
- **Not applicable**: D-Modem does not have the function.

| Clause | D-Modem | Status |
|---|---|---|
| 4.2 Connector | The connector of the hardware | Hardware |
| 4.4, 4.6, 4.7.1, 4.7.2, 4.7.4, 4.7.5, 4.9 (electrical) | The Si3056 DAA in its TBR 21 setting (`dmodemd`, `docs/hardware-details.md`) | Hardware |
| 4.5 Ring detector | The DAA finds the ring signal. The core counts the rings (`S0`). | Hardware |
| 4.7.3.1 Mean transmit level | The data pumps set their levels in dBm0 (for example, the power parameters of V.34 and V.90 in `dsp/dp_v34.cpp`). `S91` makes the level lower, from -9 dBm0 to -30 dBm0. The level in dBV depends on the transmit gain of the DAA, which stays at its reset value. | Not measured |
| 4.7.3.2 to 4.7.3.4 Peak and spectrum | The pumps filter their output to the voice band. The level in dBV depends on the DAA. | Not measured |
| 4.8.1.1 Blind dialling | `ATX0`, `ATX1` and `ATX3` dial 2.7 s after off hook (`BLIND_MS` in `dsp/dp_callprog.cpp`), or `S6` seconds if `S6` is more than 2. Before this audit, 2 s. | Obeys |
| 4.8.1.2 Dialling after a dial tone | `ATX2` and `ATX4` (the default) dial after 1 s of dial tone. Gaps of 1 s at most in a cadence are included, so the cadence of 4.8.1.2 operates. The filters are at 330 Hz, 425 Hz, 440 Hz and 480 Hz, on blocks of 10 ms. The test `RingTones.DialToneEachCountry` gives single tones from 300 Hz to 500 Hz in steps of 10 Hz. Before this audit, tones of 300 Hz and 500 Hz were not identified. | Obeys (frequency); Not measured (level in dBV) |
| 4.8.2.1 DTMF frequencies | The exact frequencies (`DtmfGen` in `dsp/dsp_util.cpp`) | Obeys |
| 4.8.2.2.2 DTMF twist | High group 2 dB above the low group | Obeys |
| 4.8.2.2.1 DTMF levels | High group -9.5 dBm0, low group -11.5 dBm0. The level in dBV depends on the DAA. | Not measured |
| 4.8.2.3 DTMF distortion | Two pure sine waves | Obeys |
| 4.8.2.4, 4.8.2.5 DTMF times | `S11` sets the tone time and the pause time (default 100 ms, values from 41 ms) | Obeys |
| 4.8.3 Repeated call attempts | The modem does not repeat a call by itself. For the calls of the DTE, the modem applies the limits of the country (`core/national.cpp`): 5 s at least after an unsuccessful call to a number (`DELAYED`), 15 unsuccessful calls at most (`BLACKLISTED`). `AT*D` and `AT*B` list the numbers. Test `Core.NationalRules`. | Obeys |
| 4.9 Time on hook before a new call | The DAA releases the line. An `ATD` less than 1.5 s after the end of the last call waits until 1.5 s have passed, then goes off hook (`dial_rules()` in `core/modem.cpp`). Test `Core.NationalRules`. | Obeys |
