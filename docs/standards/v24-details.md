# V.24 and V.28: technical details

This page gives the circuits of V.24 that a modem uses, the levels of
V.28, and the compliance of D-Modem. For a summary, refer to
[V.24 and V.28](v24.md).

## The circuits (V.24)

| Circuit | Name | Direction | Function |
|---|---|---|---|
| 102 | Signal ground | | |
| 103 | Transmitted data (TXD) | To the modem | |
| 104 | Received data (RXD) | To the DTE | |
| 105 | Request to send (RTS) | To the modem | With 133, flow control from the DTE |
| 106 | Ready for sending (CTS) | To the DTE | Flow control from the modem |
| 107 | Data set ready (DSR) | To the DTE | `&S` |
| 108/2 | Data terminal ready (DTR) | To the modem | `&D`: OFF hangs up or goes to command mode |
| 109 | Data channel received line signal detector (DCD) | To the DTE | `&C`: ON while there is a carrier |
| 125 | Calling indicator (RI) | To the DTE | ON during each ring |

## The levels (V.28)

| Item | Requirement |
|---|---|
| ON (binary 0, space) | +3 V to +15 V at the receiver |
| OFF (binary 1, mark) | -3 V to -15 V at the receiver |
| Generator | Not more than 25 V open circuit. Not more than 0.5 A in a short circuit. |
| Load | 3 kΩ to 7 kΩ |

## V.24 and V.28 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| 103, 104 on a pty | The data of the pty | Obeys |
| 108/2 on a pty | The speed 0 (`B0`) is DTR OFF. `&D2` hangs up. ([usage](../usage.md)) | Obeys |
| 109 on a pty | No DCD. The modem sends `NO CARRIER` and goes to command mode. | Gap (a pty has no circuit) |
| 125 on a pty | No RI. The modem sends `RING`. | Gap (a pty has no circuit) |
| 105, 106, 107 on a pty | No circuits. The operating system controls the flow. | Gap (a pty has no circuit) |
| The core | `dcore::Line` has no call for 106, 107, 109 or 125. A frontend with real circuits cannot get their state from the core. | Gap |
| V.28 levels | The pico-serial board (hardware project, `SPEC.md`): RS-232 transceivers, all eight circuits, ±15 kV ESD | Hardware |
