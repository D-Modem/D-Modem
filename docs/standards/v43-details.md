# V.43: technical details

This page gives the requirements of V.43 and the compliance of D-Modem.
For a summary, refer to [V.43](v43.md).

## The requirements

| Clause | Item | Requirement |
|---|---|---|
| 6.1 | Circuit 106 | The modem sets CTS OFF to stop the DTE |
| 6.2 | Circuit 105 or 133 | The DTE sets it OFF to stop the modem |
| 7 | DC1/DC3 | DC3 stops, DC1 starts. In-band: the data must not contain DC1 or DC3. |
| 8 | Response | After a stop, the sender can send some more characters. The receiver must have the space for them. |

## V.43 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Circuits 105, 106, 133 | A pty has no circuits. The kernel buffer of the pty stops the writer. | Not applicable (pty) |
| DC1/DC3 | `+IFC=1,1` operates only in the synchronous access mode of V.80. In the usual data mode, `+IFC` and `&K` are accepted and have no effect. | Partly |
| Response | The kernel buffer of the pty | Obeys |
| Report | `+IFC` and `&H` give the method; V.58 objects 0x50 and 0x51 report it | Obeys |
