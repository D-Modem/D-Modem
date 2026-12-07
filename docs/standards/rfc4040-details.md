# RFC 4040: technical details

This page gives the requirements of RFC 4040 and the compliance of
D-Modem. For a summary, refer to [RFC 4040](rfc4040.md).

## CLEARMODE in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| 3 | No coding: each octet as it is, the sign bit in the most significant bit | The octets of the modem go to RTP as they are | Obeys |
| 3 | A sample rate of 8000 Hz | 160 octets each 20 ms | Obeys |
| 3 | The number of samples is less than the MTU | 160 octets (or 80 or 40 with a shorter packet time) | Obeys |
| 3 | The timestamp as RFC 3550 tells | As for G.711 | Obeys |
| 3 | The marker bit is always 0 | `send_part()` does not set it on CLEARMODE. `clearmode_test.py` checks it. | Obeys (fixed in batch F) |
| 3 | No silence suppression | D-Modem sends a packet each 20 ms | Obeys |
| 4 | `audio/clearmode`, a dynamic payload type, `CLEARMODE/8000` in SDP | Payload type 97 in an offer, the number of the far end in an answer | Obeys |
| 3 | No signals as events on a clear channel (telephone events would be data) | No `telephone-event` on a CLEARMODE line | Obeys |
| 1 | No transcoding of the channel | `SIP_CLEARMODE=no` refuses CLEARMODE. D-Modem never changes CLEARMODE to G.711. | Obeys |
