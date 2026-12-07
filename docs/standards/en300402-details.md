# EN 300 402: technical details

This page gives the main requirements of EN 300 402-2 (Q.921 for
Europe) and the compliance of D-Modem. For a summary, refer to
[EN 300 402](en300402.md).

## The requirements

| Clause (Q.921) | Item | Requirement |
|---|---|---|
| 3.3 | Address | SAPI 0 for call control, SAPI 63 for TEI management. TEI 0 to 63 fixed, 64 to 126 automatic, 127 broadcast. |
| 5.3 | TEI management | Identity request, assignment, check and removal |
| 5.5 | Multiple frame operation | SABME, UA, I, RR, RNR, REJ, DISC, DM, FRMR |
| 5.9 | Parameters | T200 = 1 s, N200 = 3, N201 = 260 octets, k = 1 on a basic rate interface, T203 = 10 s |

## EN 300 402 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Layer 2 | The mISDN `ISDN_P_LAPD_TE` socket of the Linux kernel | Not applicable (the kernel) |
| TEI | Automatic, by the kernel | Not applicable (the kernel) |
| Link set-up | DL-ESTABLISH-REQUEST before the first message of a call. Messages wait until layer 2 is up. | Obeys |
| Link failure | DL-RELEASE-INDICATION goes to the call control. An active call waits T309 and asks the link to come back ([EN 300 403-1](en300403-details.md#en-300-403-1-in-d-modem)). | Obeys |
| Broadcast SETUP | Received on DL-UNITDATA-INDICATION | Obeys |
