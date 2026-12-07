# ES 201 912: technical details

This page gives the requirements of protocol 1 of ES 201 912 V1.2.1
(2004-08), clause 5, and the compliance of D-Modem. For a summary,
refer to [ES 201 912](es201912.md).

## The call – ES 201 912/2004 § 5.2

| Clause | Item | Requirement |
|---|---|---|
| 5.2.1 | Submission | The SM-TE calls the SM-SC. The SM-SC answers and sends DLL_SMS_EST. The SM-TE sends DLL_SMS_DATA with an SMS-SUBMIT. |
| 5.2.2 | Delivery | The SM-SC calls the SM-TE. Its caller ID is the SM-SC number, then one digit of SME subaddress, then one digit of deliver mode. |
| 5.2.2 | Deliver mode | 0 or 1: the SM-TE answers the call. 2 to 9: the SM-SC releases the call, and the SM-TE calls back to get the message. |

## The physical layer – ES 201 912/2004 § 5.3.1

| Clause | Item | Requirement |
|---|---|---|
| 5.3.1 | Modulation | 1200 baud FSK, half duplex, as in EN 300 659-2 (send) and ES 200 778-2 (receive) |
| 5.3.1 | First frame | The side that answers sends the first FSK frame |
| 5.3.1 | T10 | The side that answers waits n × 100 ms (n from 1 to 256, set by the network operator) before the first frame |
| 5.3.1 | T11 | 100 ms at least between two frames, for the echo suppressors of V.25 |

## The data link layer – ES 201 912/2004 § 5.3.2

| Clause | Item | Requirement |
|---|---|---|
| 5.3.2.1 | Mark signal | 80 ± 25 mark bits before the message type |
| 5.3.2.1 | Message type | DLL_SMS_DATA 11h, ERROR 12h, EST 13h, REL 14h, ACK 15h, NACK 16h. The top bit is the extension bit: 1 if the payload is complete, 0 if more segments follow. |
| 5.3.2.1 | Message length | The octets of the payload, 176 at most |
| 5.3.2.1 | Checksum | The two's complement of the sum, modulo 256, of the type, the length and the payload. Then 1 to 10 mark bits. |
| 5.3.2.2 | Errors | The receiver sends DLL_SMS_ERROR with one octet: 01 checksum, 02 length, 03 unknown type, 04 extension not supported, FF other. The sender sends its last message again. After the second error for the same message, the two sides release the call. |
| 5.3.2.3 | T12 | The sender of a message waits 4000 ms for the reply. When T12 expires, the sender releases the call. |

## The transfer layer and the terminal – ES 201 912/2004 § 5.3.3, 5.5

| Clause | Item | Requirement |
|---|---|---|
| 5.3.3 | Transfer layer | 3GPP TS 23.040. The receiver confirms each SMS-SUBMIT, SMS-DELIVER, SMS-COMMAND and SMS-STATUS-REPORT. |
| 5.5.1 | SM-SC numbers | The SM-TE keeps one SM-SC number and one subaddress digit for each provider, and compares the caller ID with them |
| 5.5.2 | Ringing | The SM-TE can suppress the ring for a call from the SM-SC |
| 5.5.3 | Memory full | The SM-TE answers only for deliver mode 0, and sends a negative report |

## ES 201 912 in D-Modem

`dsp/dp_sms.cpp` is the data link layer. `dsp/sms_pdu.cpp` makes and
reads the messages of the transfer layer. The status values are the
same as on the [TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 5.3.1 Modulation | V.23 forward channel, 1300 Hz and 2100 Hz, 1200 bit/s, half duplex | Obeys |
| 5.3.1 First frame | The answering side sends DLL_SMS_EST | Obeys |
| 5.3.1 T10 | 300 ms (n = 3) | Obeys |
| 5.3.1 T11 | 100 ms before each message after the first. It was 25 ms, and 0 ms before DLL_SMS_REL; corrected in this audit. | Obeys |
| 5.3.2.1 Mark signal | 80 bits | Obeys |
| 5.3.2.1 Message type | The six types, with the extension bit set | Obeys |
| 5.3.2.1 Segments | A message with the extension bit at 0 gets DLL_SMS_ERROR 04. It was cause 03; corrected in this audit. | Obeys (segments not supported, as clause 5.3.2.2 permits) |
| 5.3.2.1 Message length | A message longer than 176 octets gets DLL_SMS_ERROR 02. A line from the DTE that makes a TPDU longer than 176 octets gets `ERROR`. Before this audit, the limit was 255. | Obeys |
| 5.3.2.1 Checksum | Calculated and examined, then 10 mark bits | Obeys |
| 5.3.2.2 Errors | Codes 01, 02, 03 and 04. The last message goes again. A second DLL_SMS_ERROR ends the call. Before this audit, the message went again with no limit. | Obeys |
| 5.3.2.3 T12 | The two sides wait 4 s, then release the call. The calling side sends DLL_SMS_REL 3 s after the last message of the answering side, if its DTE has no data, thus before T12 expires. Before this audit, the wait was 3 s and the message went out three times. | Obeys |
| 5.3.3 Transfer layer | SMS-SUBMIT and SMS-DELIVER are made and read. Other TPDUs go to and from the DTE in hex. The answering side confirms each DLL_SMS_DATA with DLL_SMS_ACK. Its payload is an SMS-SUBMIT-REPORT with the time stamp for an SMS-SUBMIT, and an SMS-DELIVER-REPORT for an SMS-DELIVER (`sms::report()`, test `SmsPdu.Reports`). | Obeys |
| Protocol 2 (clause 6) | Not supported | Does not obey (optional) |
| 5.2.2, 5.5 Caller ID of the SM-SC, deliver mode, ringing, memory | The modem gives the caller ID to the DTE (`NMBR =`). The DTE must compare it with its SM-SC numbers and choose to answer. | Not applicable (DTE) |

The tests `CoreSms.SubmitsThenReleases`, `CoreSms.Delivers` and
`CoreSms.NothingToSend` connect two modems with SMS pumps, end to end.
