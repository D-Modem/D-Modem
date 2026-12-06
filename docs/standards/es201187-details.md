# ES 201 187: technical details

This page gives the limits of ES 201 187 V1.1.1 (1999-03) and the
compliance of D-Modem. For a summary, refer to
[ES 201 187](es201187.md). The tests use 50 V DC through a feed
resistor.

## The limits

| Clause | Item | Limit | Feed resistor |
|---|---|---|---|
| 4.1 | User information | How to select pulse dialling and how to set its parameters | |
| 4.2.1 | Pulse speed | 10 ± 1 pulses each second | 1000 Ω |
| 4.2.2 | Make current | 20 mA at least | 2050 Ω |
| 4.2.3 | Break current | 0.5 mA at most | 500 Ω |
| 4.2.4 | Break ratio | 63 % to 72 % of the pulse, or 56 % to 64 % (as the network requires) | 1000 Ω |
| 4.2.5 | Pulse shape | The fall of the current from make to break stays in a mask (for example, 4 mA between 0.28 ms and 6.1 ms after the start of the fall). The rise from break to make is 2 ms at most. | 1000 Ω |
| 4.2.6 | Code | The digit n is n breaks. The digit 0 is 10 breaks. | 1000 Ω |
| 4.2.7 | Time between digits | 720 ms at least. Less than 2 s is recommended. | 1000 Ω |
| 4.2.8 | Before and after a digit | 500 ms of loop current before the first break, 100 ms after the last break | 1000 Ω |

## ES 201 187 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

`CallProgPump` in `dsp/dp_callprog.cpp` reads the times of the country:
`PulseDialMakeTime` and `PulseDialBreakTime` in ms,
`PulseBetweenDigitsInterval` in units of 10 ms, and
`PulseDialDigitPattern`. The host opens and closes the loop
(`MDMPRM_PULSE_HOOK`). If the line cannot pulse (for example, a SIP
line), the modem dials with DTMF.

| Clause | D-Modem | Status |
|---|---|---|
| 4.1 User information | `ATP`, and `P` in the dial string of `ATD`, in the AT command manual (`docs/at/`) | Obeys |
| 4.2.1 Pulse speed | Make and break together are 100 ms in each record (for example, 33 ms and 67 ms in `CTR21EUROPE`) | Obeys |
| 4.2.2, 4.2.3, 4.2.5 Currents and shape | The DAA | Hardware |
| 4.2.4 Break ratio | 67 % (`CTR21EUROPE` and others), 60 % (Austria, Bulgaria), 64 % (USA) | Obeys |
| 4.2.6 Code | Pattern 1: n breaks, 0 is 10 breaks. Pattern 2 (n + 1 breaks) and pattern 3 (10 - n breaks) are for countries that use other codes. | Obeys (pattern 1) |
| 4.2.7 Time between digits | 800 ms in the European records (`80` × 10 ms) | Obeys |
| 4.2.8 Before the first digit | Dialling starts after the dial tone (1 s) or after 2 s | Obeys |
| 4.2.8 After the last digit | Call progress waits for the answer after the last digit | Obeys |
