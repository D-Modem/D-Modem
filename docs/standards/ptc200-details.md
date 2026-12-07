# PTC 200: technical details

This page gives the rules of PTC 200 that apply to the software of a
modem, from the Telepermit notices, and the compliance of D-Modem. For
a summary, refer to [PTC 200](ptc200.md).

## PTC 200 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Rule | D-Modem | Status |
|---|---|---|
| Answer 3 s to 30 s after the ring signal starts | `NEW_ZEALAND` has a minimum of 3 s (`core/national.cpp`, added in this audit). The first `RING` comes at 2.5 s, so `S0=1` answers at the second `RING`, at about 5.5 s. The user must keep `S0` small enough for 30 s (`S0=10` or less with the 3 s cadence of New Zealand). | Obeys (3 s); the user sets `S0` for 30 s |
| 10 attempts in 30 minutes, 30 s on hook between them | The modem does not dial again by itself. For the calls of the DTE, it applies the rule: `DELAYED` before 30 s, `BLACKLISTED` after 10 unsuccessful calls in 30 minutes (`core/national.cpp`). | Obeys |
| 5 s between automatic calls to different numbers | As above | Not applicable |
| No automatic call to 111 | The modem dials only the number that the DTE gives | Not applicable |
| Pulse dialling not suitable | `ATDP` is available. The user must not use it in New Zealand. | Not applicable (user) |
| The full text of PTC 200 | Not available to this audit | Not measured |
