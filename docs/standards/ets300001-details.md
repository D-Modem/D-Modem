# ETS 300 001: technical details

This page gives the clauses of ETS 300 001 (January 1997) that apply to
the software of a modem, and the compliance of D-Modem. For a summary,
refer to [ETS 300 001](ets300001.md). The clauses for the line
interface (chapters 2, 3, 4.1 to 4.3, 7 and 8) apply to the hardware.

## Transmit levels – ETS 300 001/1997 § 4.4.2.2

The mean power of data signals, over each 200 ms, into the load of the
country, must not be more than Pd1 (one direction) or Pd2 (two
directions). The national notes include:

| Country | Rule |
|---|---|
| Austria | -6.0 dBm for code signals |
| Czech Republic | Adjustable from -15 dBm to 0 dBm in steps of 3 dB at most. Default -10 dBm. The user cannot change it. |
| France | Adjustable from 0 dBm to -15 dBm in steps of 4 dB at most. Factory value -10 dBm. -6 dBm for code signals. |
| Italy | From -3 dBm to -15 dBm, 300 Hz to 3400 Hz. Steps of 2 dB at most if adjustable. |
| Spain | -10 dBm at most for a fixed level. If adjustable to more than -10 dBm: -3 dBm at most, -10 dBm and -13 dBm available, and the user cannot change it. A single tone must not be at 2280 ± 25 Hz, 2500 ± 25 Hz or 2600 ± 50 Hz. |

## The calling functions – ETS 300 001/1997 § 5

| Clause | Item | Rule |
|---|---|---|
| 5.2 | Dial tone detector | The sensitivity and the insensitivity of each country |
| 5.3 | Loop disconnect dialling | The pulse speed, the break ratio and the time between digits of each country. Refer to [ES 201 187](es201187-details.md). |
| 5.4 | DTMF | The frequencies, the levels, the rise and fall times, and the tone and pause times of each country. Refer to [ES 201 235](es201235-details.md). |
| 5.6.3 | Start of the dialling | The time after off hook, with or without a dial tone |
| 5.6.6 | Time limit of a transmission | A limit for the time of an automatic call in some countries |
| 5.6.7.1 | Repeated call attempts | The time t10 before the second attempt and t11 before each attempt after it (table below) |
| 5.6.7.2 | Number of repeated attempts | The highest number of attempts to one number |
| 5.7 | Identification tones | The calling tone of data terminals |

Table 5.6.7.1 gives these values (a blank is "refer to the national
notes"):

| Country | t10 (s) | t11 (min) |
|---|---|---|
| Austria | 5 | 0.5 |
| Belgium, Cyprus, Greece, Hungary, Iceland, Ireland, Italy, Luxembourg, Netherlands, Norway, Finland, Bulgaria, Switzerland | 5 | 1 |
| Denmark | 2 | 1/30 |
| Poland | 5 | 2 |
| Portugal | 60 | 1 |
| Sweden | 3 | 1 |
| Czech Republic | 30 (or 5 to 30 with a limit of 12) | |
| France, Germany, Malta, Spain, United Kingdom | | |

Some national notes:

| Country | Rule |
|---|---|
| Germany (D) 1 | 30 s at least between two unsuccessful automatic attempts. Or, with 5 s to 30 s between attempts, 12 attempts at most. A new series starts after a successful call, after a manual action, or after 120 min. |
| Czech Republic (CZ) 1 | The same as Germany, with t10 = 30 s |
| Bulgaria (BG) 1 | 12 attempts at most to one number. 5 s before the second and third attempts, 60 s before each attempt after them. |
| France (F) 1 | 2 s after an outgoing call, 6 s after an incoming call, 1 min before a new attempt to the same number after an unsuccessful attempt |
| Norway (N) 1 | The rule applies also when external software controls the repeated calls. The terminal must apply the limits itself. |
| Switzerland (CH) 1 | Automatic redial only after an unsuccessful attempt (no dial tone, busy, more than 11 ring cycles, or 100 s without a signal). 5 repeated calls at most after a call to an incompatible destination. |
| United Kingdom (GB) 1 | 5 s at least between attempts. 15 automatic repeat attempts at most to one number. |

## The answering functions – ETS 300 001/1997 § 6

| Clause | Item | Rule |
|---|---|---|
| 6.2 | Ring detector | The sensitivity and insensitivity of each country |
| 6.3.1 | Time to off hook | From the start of the ring signal to off hook: more than t1, less than t2. Examples: Austria 7 s at most, Belgium 4 s to 20 s, Cyprus 6 s to 20 s, Denmark 1.5 s to 60 s, France 5 s to 15 s, Ireland 9 s at most, Italy 6 s to 22 s, Luxembourg 5 s to 15 s, Netherlands 1 s at least. |
| 6.3.3 | Answering signal | The answer tone after off hook |
| 6.4.1 | Time limit without control | A terminal that does not monitor the call goes on hook after t6. Examples: Belgium 300 s, Finland 90 s, France 180 s, Netherlands 120 s. |
| 6.4.2 | Time limit with control | A terminal that monitors the data, the speech or the remote signals goes on hook when the signals stop |

## Special functions – ETS 300 001/1997 § 9

| Clause | Item |
|---|---|
| 9.1 | Register recall (hook flash): the break time of each country |
| 9.2 | Meter pulses (12 kHz or 16 kHz): the terminal must not malfunction |
| 9.3 | Disabling of echo control devices: the 2100 Hz tone and its phase reversals |
| 9.5 | Detection of the dial tone, the special dial tone, the busy tone, the congestion tone, the ringing tone and the special information tone |
| 9.6 | Detection of the answer tone, speech and data from the remote party |

## ETS 300 001 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 4.4.2.2 Transmit level | `S91` sets the data transmit level from -9 dBm0 to -30 dBm0 in steps of 1 dB (`core/national.cpp`, `Modem::sreg()`). France: -10 dBm0 by default, the user can change it. Spain and the Czech Republic: -10 dBm0, the user cannot change it. Italy: -9 dBm0 by default. A level above -9 dBm0 (France: 0 dBm, Italy: -3 dBm) is not available. Test: `Core.NationalRules`, `DmodemCxx.TransmitLevel`. | Obeys (in dBm0); Not measured (dBm) |
| 5.2, 9.5.1 Dial tone | Filters at 330 Hz, 425 Hz, 440 Hz and 480 Hz (300 Hz to 500 Hz). The values of each country (`DialTone...` in `homolog_data.cpp`) are not read by the open data pumps. | Not measured |
| 5.3 Loop disconnect dialling | The make and break times of each country (`PulseDial...`) | Obeys (refer to [ES 201 187](es201187-details.md#es-201-187-in-d-modem)) |
| 5.4 DTMF | Refer to [ES 201 235](es201235-details.md#es-201-235-in-d-modem) | Partly |
| 5.6.7 Repeated call attempts | The modem applies t10, t11 and the national notes to the calls of the DTE (`core/national.cpp`). Before the time, `ATD` gives `DELAYED`. After the highest number of attempts (15, Bulgaria 12), it gives `BLACKLISTED`. `AT*D` and `AT*B` list the numbers. A successful call, or the end of the series (120 min), starts a new series. France: 2 s on hook after an outgoing call, 6 s after an incoming call. Where t10 or t11 is less than the 5 s of TBR 21 4.8.3 (Denmark 2 s, Sweden 3 s), the modem waits 5 s. Test `Core.NationalRules`. | Obeys (TBR 21's 5 s where it is longer) |
| 6.3.1 Time to off hook | `S0` sets the number of rings. The first `RING` comes 2.5 s after the start of the ring signal. For Belgium, Cyprus, France, Italy and Luxembourg, the auto answer waits for t1: it answers at the first `RING` after t1 (`core/national.cpp`, test `RingTones.AnswerNotTooSoon`). The maximum t2 depends on `S0`, which the user sets. | Obeys (t1); the user must keep `S0` below t2 |
| 6.4 Time limit of a call | The modem goes on hook when the carrier stops (`S10`). | Obeys (data calls) |
| 9.1 Register recall | `AT!` with `S24`. `homolog_data.cpp` sets `S24` for each country. | Obeys |
| 9.2 Meter pulses | The DAA and the receive filters | Not measured |
| 9.3 Echo control devices | 2100 Hz with phase reversals each 450 ms ([V.25](v25-details.md)) | Obeys |
| 9.5 Network tones | Busy and congestion cadences from the country record, and the tones of E.180 (`dsp/tones.cpp`) | Not measured |
| 9.6.1 Answer tone | 2100 Hz and 2225 Hz | Obeys |

The values in `core/homolog_data.cpp` came from the Smart Link driver.
A check of each record against the tables of ETS 300 001 is on the
plan.
