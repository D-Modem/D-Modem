# RFC 3711 and RFC 4568: technical details

This page gives the requirements of RFC 3711 and RFC 4568, and the
compliance of D-Modem. For a summary, refer to [RFC 3711](rfc3711.md).

## The crypto suites of D-Modem

| Suite | Master key and salt | Tag | In an offer |
|---|---|---|---|
| AES_CM_128_HMAC_SHA1_80 | 16 + 14 octets | 80 bits | Tag 1 |
| AES_CM_128_HMAC_SHA1_32 | 16 + 14 octets | 32 bits | Tag 2 |
| AES_256_CM_HMAC_SHA1_80 (RFC 6188) | 32 + 14 octets | 80 bits | Accepted |
| AES_256_CM_HMAC_SHA1_32 (RFC 6188) | 32 + 14 octets | 32 bits | Accepted |

## SRTP in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| RFC 3711 5 | AES counter mode and HMAC-SHA1 are mandatory to implement | libre (`srtp`) | Obeys |
| RFC 3711 5 | The NULL cipher is mandatory to implement | RFC 4568 gives it only as the session parameter `UNENCRYPTED_SRTP`. D-Modem refuses that parameter. | Partly |
| RFC 3711 3.3.2 | Replay protection | libre: a window of 64 packets | Obeys |
| RFC 3711 3.4 | SRTCP: the RTCP packets encrypted and authenticated, with the index and the E bit | `Srtp::protect_rtcp()` and `open_rtcp()`. `clearmode_test.py --srtp` checks the tag and decrypts the report. | Obeys (fixed in batch F) |
| RFC 4568 4 | A new master key for each session | `rand_bytes()` for each call | Obeys |
| RFC 4568 5.1 | An offer has one or more `a=crypto` lines, each with a different tag | Tags 1 and 2 | Obeys |
| RFC 4568 7.1.2 | The answer has one `a=crypto` line with the tag and suite of the accepted line, and the key of the answerer | As required | Obeys |
| RFC 4568 6.1 | A key with an MKI: each packet carries the MKI | D-Modem does not use MKIs. It does not accept a line with an MKI, or with more than one key, and uses the next line. | Obeys (fixed in batch F) |
| RFC 4568 6.3 | A session parameter that is not known and does not start with `-` makes the line not valid | `WSH`, `FEC_ORDER` and `-` parameters are ignored. Each other parameter (for example `KDR`, `UNENCRYPTED_SRTP`, `FEC_KEY`) makes D-Modem use the next line. | Obeys (fixed in batch F) |
| RFC 4568 6.1 | The key lifetime | Ignored. No call of D-Modem sends 2^31 packets. | Obeys |
| RFC 4568 8.3 | The keys are secret only if the signalling is secure | SIP has no TLS ([RFC 3261](rfc3261-details.md#sip-in-d-modem)) | Gap |
