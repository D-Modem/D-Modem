# RFC 3261: technical details

This page gives the requirements of RFC 3261, RFC 3263 and RFC 3323 for
a user agent, and the compliance of D-Modem. For a summary, refer to
[RFC 3261](rfc3261.md).

## The requests and the responses that a modem uses

| Request | Use in D-Modem |
|---|---|
| REGISTER | With an account and `-L`: the binding for incoming calls, 300 s, sent again before it expires |
| INVITE | A call that the modem dials, or a call to the modem. A re-INVITE changes the media (T.38, V.152, hold). |
| ACK | Confirms the final response to an INVITE |
| CANCEL | Stops an INVITE before its final response. The modem gets the `CANCEL` line and stops the ring signal. |
| BYE | Ends a call |
| OPTIONS | A question about what the user agent can do |
| UPDATE | Changes the media before the call is confirmed (libre) |

| Response | When D-Modem sends it |
|---|---|
| 180 Ringing | The call rings at the modem |
| 200 OK | The modem answers (`ATA`, `S0`) |
| 403 Forbidden | The request comes from a host that is not the registrar or in `SIP_ACCEPT_FROM` |
| 415 Unsupported Media Type | The body of the INVITE is not SDP |
| 420 Bad Extension | The INVITE requires an extension (a `Require` header) |
| 480 Temporarily Unavailable | `dmodemd` does not listen (no `-L`), or it stops |
| 486 Busy Here | The modem has a call |
| 488 Not Acceptable Here | The offer has no G.711 or CLEARMODE audio |

## Finding the server (RFC 3263)

For a host name without a port, the user agent finds the server in this
sequence:

1. The NAPTR records (`SIP+D2T` for TCP, `SIP+D2U` for UDP).
2. If there are no NAPTR records, the SRV records (`_sip._tcp`, then
   `_sip._udp`).
3. If there are no SRV records, the A and AAAA records, on port 5060.

A host name with a port uses only its A and AAAA records.

## SIP in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| 18 | All SIP elements must implement UDP and TCP. | UDP on each address, and TCP on the same port (`SIP_TCP=no` disables TCP). | Obeys |
| 18.1.1 | A request that is larger than 1300 octets (the path MTU is not known) must go on TCP. | The D-Modem fork of libre (`src/sip/request.c`, from `v4.13.0-dmodem.2`) sends a request that is larger than 1300 octets on TCP, with a Via of `SIP/2.0/TCP`. If the far end refuses the TCP connection, libre sends the request again on UDP. A libre that is not the fork (`DMODEM_LIBRE=system`) does not do this. Test: `sip_tcp_test.py`. | Obeys |
| 26.3.1 | A user agent should be able to start TLS. | No TLS and no `sips:` URIs. | Gap |
| 22, 26.3.1 | A user agent must implement Digest authentication. | libre answers 401 and 407 with Digest, MD5 or SHA-256 (RFC 8760). | Obeys |
| 11 | All user agents must support OPTIONS. | 200 with `Allow` and `Accept: application/sdp`. 403 to a host that is not allowed. | Obeys |
| 8.2.1 | A request with a method that the UAS does not know gets 501 (or 405 with `Allow`). | libre sends 501, or 405 in a dialog. | Obeys |
| 8.2.2.3 | A request that requires an option tag that the UAS does not know gets 420 with `Unsupported`. | 420 with each tag of the `Require` headers in `Unsupported` (`on_require()`). | Obeys (fixed in batch F) |
| 8.2.3 | A body of a type that the UAS cannot use gets 415 with `Accept`. | 415 with `Accept: application/sdp` (`on_invite()`). | Obeys (fixed in batch F) |
| RFC 3262 | A UAS that does not support reliable provisional responses refuses an INVITE that requires `100rel`. | 420 with `Unsupported: 100rel`. A `Supported: 100rel` is ignored. | Obeys |
| 13.3.1.4, 17.2.1 | The UAS sends the 2xx again until the ACK comes. | libre (sipsess) | Obeys |
| 14.1 | A re-INVITE while one is in progress gets 491. The UAC tries again after a random time. | libre (sipsess) | Obeys |
| 9 | CANCEL stops a pending INVITE with 487. | libre. The modem gets the `CANCEL` line. | Obeys |
| 10 | REGISTER, with the expiry time, sent again before it expires. | 300 s. libre refreshes it. | Obeys |
| 8.1.1 | Each request has To, From, Call-ID, CSeq, Max-Forwards (70) and Via with a branch that starts with `z9hG4bK`. | libre | Obeys |
| RFC 3263 | NAPTR, then SRV, then A and AAAA. | As above (`sip.cpp`). `SIP_LOG_LEVEL=3` logs each lookup. | Obeys |
| RFC 3323 | A user agent with no account sends the anonymous URI. A `Privacy` header of `id`, `user` or `header` withholds the caller. | `"Anonymous" <sip:anonymous@anonymous.invalid>`. `caller_of()` withholds the number and the name. | Obeys |
| RFC 3325 | The caller from `P-Asserted-Identity` when it is there. | `tell_caller()` | Obeys |
