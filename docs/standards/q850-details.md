# Q.850: technical details

This page gives the requirements of Q.850 and the compliance of
D-Modem. For a summary, refer to [Q.850](q850.md).

## The cause element – Q.850/2018 § 2.2

| Octet | Item | Requirement |
|---|---|---|
| 3 | Coding standard, location | ITU-T coding (00). Location 0 is the user, 1 the private network of the local user, 2 the public network of the local user, 4 the public network of the remote user, 7 an international network. |
| 3a | Recommendation | Optional |
| 4 | Cause value | Seven bits, in classes: normal (0 to 31), resource unavailable (32 to 47), service not available (48 to 63), not implemented (64 to 79), invalid message (80 to 95), protocol error (96 to 111), interworking (127) |
| 5 | Diagnostic | Optional, for some causes |

## The values that a modem uses most

| Value | Meaning |
|---|---|
| 1 | Unallocated (unassigned) number |
| 16 | Normal call clearing |
| 17 | User busy |
| 18 | No user responding |
| 19 | No answer from user (user alerted) |
| 21 | Call rejected |
| 27 | Destination out of order |
| 28 | Invalid number format |
| 31 | Normal, unspecified |
| 34 | No circuit/channel available |
| 41 | Temporary failure |
| 65 | Bearer capability not implemented |
| 88 | Incompatible destination |
| 97, 101 | Message type unknown; message not compatible with the call state |
| 102 | Recovery on timer expiry |

## Q.850 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Coding | ITU-T coding, location 0 (user). Octet 3a is accepted on receive. (`Q931::cause_ie()`) | Obeys |
| Values sent | 16, 17, 31, 81, 97, 101, 102 in the correct cases | Obeys |
| Values received | 17 gives `BUSY`. 18 and 19 give `NO ANSWER`. Each other value gives `NO CARRIER`. (`MisdnLine::result_of()`) | Obeys |
| Report to the DTE | `AT+CEER` (3GPP TS 27.007 8.10) gives `+CEER: <cause> <text>` for the last call. The cause comes from Q.931, from the SIP `Reason` header (RFC 3326), or from the SIP status code (RFC 3398 8.2.6.1). Without a cause from the line, the modem gives its own reason as a cause (for example 17 for `BUSY`, 88 when no modem answered). Tests `Core.Ceer` and `Core.Q850`. | Obeys |
| CAPI | After a call that failed, `dmodem-capid` sends `AT+CEER` and gives `0x3480` with the cause in `DISCONNECT_IND`. A modem without `+CEER` gives `0x3490`, `0x3491` or `0x3493` from the result code. Test `Capi.Failures`. | Obeys |
