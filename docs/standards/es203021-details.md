# ES 203 021: technical details

This page gives the differences between ES 203 021 and
[TBR 21](tbr21-details.md), and the compliance of D-Modem. For a
summary, refer to [ES 203 021](es203021.md). A clause number such as
"2/4.2.1" is clause 4.2.1 of part 2.

## Rules that are the same as in TBR 21

These rules have the same limits as TBR 21. For the limits, refer to
[TBR 21: technical details](tbr21-details.md).

| ES 203 021 | TBR 21 | Item |
|---|---|---|
| 2/4.2.1 | 4.7.3.1 | Mean transmit level: -9.7 dBV, 200 Hz to 3800 Hz, over 1 minute |
| 2/4.2.2 | 4.7.3.2 | Peak voltage: 5 V peak to peak |
| 2/4.4 | 4.8.3 | Repeated call attempts: 5 s at least between attempts, 15 at most |
| 3/4.3 | 4.3.1 | The two polarities |
| 3/4.4.1, 3/4.4.2 | 4.4.1, 4.4.2 | The on-hook DC resistance and the ring signal |
| 3/4.5 | 4.5 | The ring detector |
| 3/4.6.1, 3/4.6.2 | 4.6.1, 4.6.2 | The change to off hook |
| 3/4.7.2 | 4.7.2 | The off-hook impedance |
| 3/4.8.1 | 4.8.1 | Blind dialling (2.7 s to 8 s) and dialling after a dial tone (8 s, 300 Hz to 500 Hz) |
| 3/4.8.2 | 4.8.2 | DTMF |
| 3/4.9 | 4.9 | The change to on hook (200 ms, then 1.5 s before a new call) |

## Rules that are different or new

| ES 203 021 | Item | Rule |
|---|---|---|
| 1/4.2 | Connectors | The PSTN connector as in TBR 21. New: the connectors for 2-wire (A2O, A2S) and 4-wire (A4O, A4S) leased lines. |
| 2/4.1 | Balance about earth | Also in the on-hook state |
| 2/4.2.3 | Level in a 10 Hz band | The limit at 4.3 kHz is -29.7 dBV (TBR 21: -44.7 dBV). The other points are the same. |
| 2/4.2.4 | Level from 4.3 kHz to 200 kHz | -15 dBV to 6.0 kHz, then down to -44 dBV at 8.9 kHz and -58.5 dBV at 12 kHz, then -58.5 dBV to 200 kHz |
| 2/4.2.5 | Level from 200 kHz to 30 MHz (new) | -60 dBV in each band (10 kHz bands to 3 MHz, 1 MHz bands to 30 MHz), into ZRHF. This rule protects DSL in the same cable. |
| 2/4.3 | DC power (new) | The terminal must not feed DC power to the line |
| 3/4.1 | Parallel connection (new) | Up to four terminals on one line, with one terminal off hook at a time. The network can drive 100 loading units (EG 201 120). |
| 3/4.4.4 | On-hook impedance (new) | 40 kΩ at least from 0.2 kHz to 4.3 kHz, 5 kΩ at least at 12 kHz and 16 kHz. Not for a terminal that is alone on its line. |
| 3/4.6.3 | Ring trip (new) | Off hook during a ring signal: 36 mA rms at least at 25 Hz and 50 Hz |
| 3/4.6.4 | Off hook during a ring signal without DC (new) | The current goes above 70 % of the off-hook value within 40 ms |
| 3/4.7 | Off-hook state | Feed resistors from 400 Ω to 2800 Ω (TBR 21: 230 Ω to 3200 Ω). 2300 Ω for a terminal for lines with 18 mA or more. |
| 3/4.7.1 | DC characteristics | The points A to D of TBR 21. The points E and F (60 mA) are not used. |
| 3/4.8.3 | Loop disconnect dialling | Refers to [ES 201 187](es201187.md) |
| 3/4.8.4 | Register recall | Refers to ES 201 729 |
| 3/4.8.5 | A call on a low-voltage line (new) | The terminal must dial on a line of 38 V through 750 Ω |

## ES 203 021 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| Part 1, part 2 (all), part 3 (electrical) | The DAA and the line interface | Hardware |
| 2/4.2.1 to 2/4.2.4 Transmit level and spectrum | The level in dBV depends on the gain of the DAA | Not measured |
| 2/4.4 Repeated call attempts | The modem does not repeat a call by itself. It applies the limits to the calls of the DTE: `DELAYED`, `BLACKLISTED`, `AT*D` and `AT*B`. Refer to [TBR 21](tbr21-details.md). | Obeys |
| 3/4.8.1.1 Blind dialling | 2.7 s after off hook, or `S6` seconds if `S6` is more than 2 (`dsp/dp_callprog.cpp`). Before this audit, 2 s. | Obeys |
| 3/4.8.1.2 Dialling after a dial tone | 1 s of dial tone, filters at 330 Hz, 425 Hz, 440 Hz and 480 Hz. Tested from 300 Hz to 500 Hz. | Obeys (frequency) |
| 3/4.8.2 DTMF | Refer to [ES 201 235](es201235-details.md#es-201-235-in-d-modem) | Obeys (levels not measured) |
| 3/4.8.3 Loop disconnect dialling | `ATP`, with the make and break times of the country (`core/homolog_data.cpp`). Refer to [ES 201 187](es201187-details.md#es-201-187-in-d-modem). | Obeys (timing) |
| 3/4.8.4 Register recall | `AT!` and the `!` of `+VTS` (a hook flash of `S24` × 10 ms). A `!` in the dial string has no effect. | Not measured |
| 3/4.9 Time on hook before a new call | An `ATD` waits until the line was on hook for 1.5 s | Obeys |
