# RFC 2198 and RFC 5109: technical details

This page gives the requirements of RFC 2198 and RFC 5109, and the
compliance of D-Modem. For a summary, refer to [RFC 2198](rfc2198.md).

## The RED payload

| Part | Octets | Contents |
|---|---|---|
| Header of a redundant block | 4 | F = 1, the payload type (7 bits), the timestamp offset back from the packet (14 bits), the length (10 bits) |
| Header of the primary block | 1 | F = 0, the payload type |
| Data | The lengths | The redundant blocks, oldest first, then the primary block |

## Redundancy in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| 3 | The headers and the data in the correct sequence, the primary last | `dmd::red::encode()` and `decode()`, tested with the example of RFC 2198 (`rtp_red_test`) | Obeys |
| 3 | The timestamp offset fits in 14 bits and the length in 10 bits | A block that does not fit is left out | Obeys |
| 3 | The RTP timestamp and the marker bit are those of the primary block | As required | Obeys |
| 5 | `red/8000` in SDP, with `a=fmtp` of the block payload types | For PCMU, PCMA and CLEARMODE, with `SIP_RED` frames again | Obeys |
| 4 | The receiver uses the redundant blocks to replace lost packets | The jitter buffer gets a lost frame from the copies that come later, while there is time to play it | Obeys |
| 4 | The receiver ignores a block of a payload type that it does not know | As required | Obeys |
| RFC 5109 | Generic FEC | Not implemented. V.152 does not require it. | Not applicable |
