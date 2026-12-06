# CS-03: technical details

This page gives the compliance of D-Modem with CS-03 Part I. For a
summary, refer to [CS-03](cs03.md).

## CS-03 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Country record | `CANADA` uses the `USA` record: the same dial timing, DTMF and call progress values | Obeys |
| Tones | `CANADA` in `dsp/tones.cpp`: 350 Hz + 440 Hz dial tone, 480 Hz + 620 Hz busy tone | Obeys |
| Signal levels, billing delay, on hook | As [Part 68](part68-details.md#part-68-in-d-modem) | Obeys (in dBm0) |
| Canadian differences from TIA-968 | Not examined. The current text of CS-03 Part I was not available to this audit. | Not measured |
| Hardware | The line interface boards | Hardware |
