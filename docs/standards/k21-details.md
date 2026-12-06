# K.21: technical details

This page gives the main tests of K.21 for a port to the telephone line,
and the compliance of the D-Modem hardware. For a summary, refer to
[K.21](k21.md).

## The main tests (port to an external line)

The values are the usual values for a port to the telephone line. The
full values and the conditions are in the tables of K.21.

| Test | Basic level | Enhanced level | Criterion |
|---|---|---|---|
| Lightning, 10/700 µs, transversal and longitudinal | 1.5 kV | 6 kV | A |
| Power induction, 50/60 Hz | 600 V, 1 A, 0.2 s | 1.5 kV, 7.5 A, 2 s | A |
| Power contact, 50/60 Hz | 230 V, 15 min | 230 V, 15 min | B |

## K.21 in D-Modem

The hardware is in the D-Modem hardware project. The status values are
the same as on the [TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem hardware | Status |
|---|---|---|
| Surge protector | A sidactor of 275 V, 100 A (`SPEC-L.md`, `SPEC-FX.md`) | Hardware (not tested) |
| Overcurrent | A 1.25 A telecom fuse in TIP (`SPEC-L.md`) | Hardware (not tested) |
| Isolation | 1500 V rms, the capacitive barrier of the DAA. 2.5 mm creepage. | Hardware (not tested) |
| ISDN S0 port | A TVS of 58 V and a PTC (`SPEC-S0.md`) | Hardware (not tested) |
| Software | No part | Not applicable |
