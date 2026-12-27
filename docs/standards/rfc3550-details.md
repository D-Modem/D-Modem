# RFC 3550 and RFC 3551: technical details

This page gives the requirements of RFC 3550 and RFC 3551, and the
compliance of D-Modem. For a summary, refer to [RFC 3550](rfc3550.md).

## The RTCP packets of D-Modem

| Packet | Contents | When |
|---|---|---|
| SR (200) | NTP time, RTP timestamp, packets and octets sent, and a report block | D-Modem sent RTP after its last report |
| RR (201) | A report block | D-Modem sent no RTP after its last report |
| SDES (202) | CNAME: 16 random base64 characters for each call (RFC 7022) | After each SR or RR |
| BYE (203) | The SSRC of D-Modem | At the end of the call, after an empty RR and SDES |

The report block has the SSRC of the far end, the fraction lost in the
interval, and the number lost (24 bits, held at its limits). It has the
highest sequence number with its cycles, and the jitter. It has LSR, the
middle 32 bits of the NTP time of the last SR of the far end. Last, it
has DLSR, the time after that SR, in units of 1/65536 s.

The interval between reports is 5 s, multiplied by a random number from
0.5 to 1.5, and divided by 1.21828 (RFC 3550 § 6.3.1). Thus the interval is from
2.05 s to 6.16 s. The first report goes at the start of the audio.

## RTP in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| 5.1 | Version 2. The initial sequence number, timestamp and SSRC are random. | `rand_u16()` and `rand_u32()` for each call (`Media`) | Obeys |
| 5.1, RFC 3551 4.1 | The marker bit on the first packet after silence | On the first packet of the audio, and after each start of the audio. Not on CLEARMODE ([RFC 4040](rfc4040.md)). | Obeys |
| 5.1 | The timestamp increases with the sampling clock, also when no packets go | 160 for each 20 ms, also on hold and on T.38 | Obeys |
| 5.1, 5.3.1 | A receiver accepts padding, CSRCs and a header extension | `drain()` skips each of them | Obeys |
| 11 | RTP on an even port, RTCP on the next (odd) port | `open_rtp()`: an even port with a free port after it. If there is no such pair after 64 tries, RTP without RTCP. | Obeys (fixed in batch F) |
| 6.1, 6.4 | Each participant sends SR or RR, then SDES with CNAME, in a compound packet | `dmd::rtcp::report()` | Obeys (fixed in batch F) |
| 6.2, 6.3 | The interval: 5 s at the minimum, with a random factor | See above. For a call with two participants, the bandwidth rule gives the same interval. | Obeys (fixed in batch F) |
| 6.4.1, A.1, A.3, A.8 | The statistics of the report block | `dmd::rtcp::Receiver`, a source is valid after two packets in sequence | Obeys (fixed in batch F) |
| 6.6 | BYE when a source stops | At the end of the call, if a report went | Obeys (fixed in batch F) |
| A.2 | The validity check of an RTCP packet that comes in | `dmd::rtcp::parse()`. RTCP comes only from the host of the far end. | Obeys (fixed in batch F) |
| 6.5.1 | The CNAME is unique and does not change in the session | Random for each call (RFC 7022) | Obeys |
| 8.2 | Find SSRC collisions and loops | When a packet from the far end has the SSRC of D-Modem, D-Modem sends an RTCP BYE with the old SSRC and changes to a new random SSRC (`ssrc_collision()` in `sip.cpp`). A second collision in the call is a loop: D-Modem only records it in the log. | Obeys |
| RFC 3551 6 | PCMU is payload type 0, PCMA is 8, both at 8000 Hz, mono | As required | Obeys |
| RFC 3551 4.2 | The default packet time is 20 ms | 20 ms, or less if the far end asks ([V.152](v152.md)) | Obeys |
