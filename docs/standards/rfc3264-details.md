# RFC 3264 and RFC 8866: technical details

This page gives the requirements of RFC 3264 and RFC 8866, and the
compliance of D-Modem. For a summary, refer to [RFC 3264](rfc3264.md).

## The SDP of D-Modem

An offer of `dmodemd` (no SRTP, no V.150.1) has these lines:

    v=0
    o=dmodem <session id> <version> IN IP4 <address>
    s=dmodem
    c=IN IP4 <address>
    t=0 0
    m=audio <port> RTP/AVP 0 8 101 100 104 105
    a=maxmptime:20 20 - - - -
    a=rtpmap:0 PCMU/8000
    a=rtpmap:8 PCMA/8000
    a=rtpmap:101 telephone-event/8000
    a=fmtp:101 0-16
    a=rtpmap:100 X-NSE/8000
    a=fmtp:100 192-194
    a=rtpmap:104 red/8000
    a=fmtp:104 0/0/0
    a=rtpmap:105 red/8000
    a=fmtp:105 8/8/8
    a=gpmd:0 vbd=yes
    a=gpmd:8 vbd=yes
    a=ptime:20
    a=sendrecv

The RTP port is even. RTCP is on the next port ([RFC 3550](rfc3550.md)).

The `X-NSE` lines are the NSE of Cisco. `SIP_NSE=no` removes them
([Using dmodemd](../usage.md)).

## SDP in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| RFC 8866 5 | The lines in the correct sequence: `v`, `o`, `s`, then `c` and `t`, then the media. Each line ends with CRLF. `s=` is not empty. | `Call::sdp()` | Obeys |
| RFC 8866 5.7 | A `c=` line at the session level or in each media line | At the session level. The parser takes the `c=` of the media line, else that of the session. | Obeys |
| RFC 3264 5 | The session id is random. The version increases by one for each new SDP with a change, and stays the same if nothing changes. | A random id for each call. The version increases only when the media lines change. | Obeys |
| RFC 3264 6 | The answer has the same number of media lines, in the same sequence. A refused line has port 0. | `mirror()`: each line of the offer that D-Modem does not use has port 0 and the formats of the offer. | Obeys |
| RFC 3264 6.1 | The answer uses only formats of the offer, with the payload type numbers of the offer. | The answer uses the numbers of the offer for G.711, CLEARMODE, telephone-event, `red` and `v150fw`. | Obeys |
| RFC 3264 6.1 | The direction of the answer: `sendonly` gives `recvonly`, `recvonly` gives `sendonly`, `inactive` gives `inactive`. | As required (`Line::dir`). | Obeys |
| RFC 3264 8.4 | Hold: `sendonly`, `inactive`, or (old style) `c=` 0.0.0.0. | D-Modem stops its RTP for each of these. | Obeys |
| RFC 3264 5.1, 6 | An INVITE without an offer: the offer is in the 200, the answer in the ACK. | `on_answer` with `our_offer()`. | Obeys |
| RFC 8866 6.4 | `a=ptime` is the packet time that the receiver wants. | D-Modem sends `a=ptime:20`. It sends packets of 20, 10 or 5 ms as `a=maxmptime` or `a=ptime` of the far end tells (V.152). | Obeys |
| RFC 3605 | `a=rtcp` gives the RTCP port (and address) when it is not the RTP port plus one. | D-Modem reads it (`take_audio()`). | Obeys (fixed in batch F) |
| RFC 5761 | `a=rtcp-mux`: RTP and RTCP on one port. | Not offered, and not accepted. RTCP packets that come to the RTP port are ignored. | Not applicable |
| RFC 8866 5.13 | A receiver ignores an attribute that it does not know. | The parser keeps each attribute. Only the known names have an effect. | Obeys |
| RFC 3264 6 | An offer with no format that the answerer can use gets 488. | 488 when there is no G.711 or CLEARMODE audio. | Obeys |
