# FCC Part 68 and TIA-968: technical details

This page gives the rules of Part 68 that apply to the software of a
modem, and the compliance of D-Modem. For a summary, refer to
[FCC Part 68 and TIA-968](part68.md). The section numbers are the
numbers of the 2000 edition of Part 68.

## The requirements

| Section | Item | Requirement |
|---|---|---|
| 68.308(b)(1)(i) | Data signal | -9 dBm at most from 200 Hz to 3995 Hz, as a mean over 3 s |
| 68.308(b)(2)(i) | DTMF | 0 dBm at most, as a mean over 3 s. 40 digits at most for each key. |
| 68.308(b)(4) | Level setting | The user cannot set the level above the limits |
| 68.314(a)(2) | Billing delay | No data sent or received for 2 s after the answer. A fixed sequence (answer tone, training, echo disabling) is permitted. |
| 68.314(b) | On hook | -55 dBm at most |
| 68.318(b)(1) | Automatic dialling | 2 attempts to one number, or 15 with busy and reorder detection, then 60 minutes. Diallers under external computer control and alarm diallers are exempt. |
| 68.312, 68.302 and others | Hardware | On-hook impedance, REN, longitudinal balance, surge, isolation, label |

## Part 68 in D-Modem

0 dBm0 is a sine with an RMS of 16024. The status values are the same
as on the [TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Section | D-Modem | Status |
|---|---|---|
| 68.308(b)(1)(i) Data signal | The data pumps send at about -9 dBm0 (`DSP_TX_AMPLITUDE`, a peak of 8000: -9.0 dBm0). The level in dBm on the line depends on the gain of the DAA. | Obeys (in dBm0); Not measured (dBm) |
| 68.308(b)(2)(i) DTMF | -9.5 dBm0 and -11.5 dBm0, about -7.4 dBm0 together. One digit for each character of the dial string. | Obeys |
| 68.308(b)(4) Level setting | No AT command sets the transmit level | Obeys |
| 68.314(a)(2) Billing delay | `S92=2` (default): 2 s of silence after off hook, then 0.2 s, then the answer tone. `S92=0` removes the 2 s, but the handshake that follows takes more than 2 s before data. | Obeys |
| 68.314(b) On hook | The pumps send nothing on hook | Obeys (software); Hardware (DAA) |
| 68.318(b)(1) Automatic dialling | The modem does not dial again by itself. The DTE controls the dialling (exempt). | Not applicable |
| Hardware | The line interface boards of the hardware project | Hardware |
