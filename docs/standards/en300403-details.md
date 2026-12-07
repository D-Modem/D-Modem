# EN 300 403-1: technical details

This page gives the requirements of EN 300 403-1 V1.3.2 (Q.931 with the
European changes) for the user side, and the compliance of D-Modem. For
a summary, refer to [EN 300 403-1](en300403.md). The clause numbers are
the clause numbers of Q.931.

## Messages and elements – EN 300 403-1/1999 § 3, 4

| Clause | Item | Requirement |
|---|---|---|
| 4.2 | Protocol discriminator | 08h |
| 4.3 | Call reference | 1 octet on a basic rate interface. The flag is 1 in the messages from the side that did not make the call. The global call reference is 0. |
| 4.5.5 | Bearer capability | 3.1 kHz audio (A-law in Europe), speech, or unrestricted digital information (UDI) |
| 4.5.13 | Channel identification | B1, B2 or "any channel" on a basic rate interface. "Exclusive" or "preferred". |
| 4.5.12 | Cause | Coding standard, location, and a cause value of [Q.850](q850.md) |

## Call set-up and clearing – EN 300 403-1/1999 § 5.1 to 5.4

| Clause | Item | Requirement |
|---|---|---|
| 5.1 | Outgoing call | SETUP, then T303. With no answer, send SETUP again. After a second T303, clear the call. |
| 5.2 | Incoming call | Check the compatibility of the SETUP. A terminal that is not compatible does not answer (on a bus with more terminals). A busy terminal can send RELEASE COMPLETE with cause 17. Send ALERTING or CALL PROCEEDING, then CONNECT and start T313. |
| 5.3 | Clearing | DISCONNECT and T305, RELEASE and T308 (sent two times), RELEASE COMPLETE. Clear collisions as clause 5.3.5 tells. |
| 5.5 | Restart | Answer RESTART with RESTART ACKNOWLEDGE on the global call reference. Clear only the calls on the channels that RESTART names. |

## Errors – EN 300 403-1/1999 § 5.8

| Clause | Item | Requirement |
|---|---|---|
| 5.8.3 | Call reference | A message for an unknown call reference gets RELEASE COMPLETE (cause 81). RELEASE gets RELEASE COMPLETE. RELEASE COMPLETE and STATUS get no answer. |
| 5.8.4 | Message type | An unknown message type gets STATUS (cause 97). A message that is not correct in the state gets STATUS (cause 101). |
| 5.8.6, 5.8.7 | Elements | A missing mandatory element: cause 96. An unknown element: cause 99 (Q.931 Table I-2). If the element needs comprehension (bits 8 to 5 are 0000), the message has no effect. |
| 5.8.9 | Layer 2 lost | A call not in the active state is cleared internally. For an active call, start T309 and ask layer 2 to come back. When it comes back, send STATUS (cause 31) or STATUS ENQUIRY. When T309 expires, clear the call with cause 27. |
| 5.8.10, 5.8.11 | Status | Answer STATUS ENQUIRY with STATUS (cause 30). A STATUS that gives the null state clears the call. |

## Timers of the user side – EN 300 403-1/1999 § 9.2

| Timer | Value | Use |
|---|---|---|
| T303 | 4 s | SETUP with no answer |
| T305 | 30 s | DISCONNECT with no answer |
| T308 | 4 s | RELEASE with no answer |
| T309 | 6 s to 12 s, (N200 + 1) × T200 + 2 s; mandatory in EN 300 403-1 | Layer 2 lost in an active call |
| T310 | 30 s to 100 s; not necessary for the basic call (note 6) | CALL PROCEEDING with nothing after it |
| T313 | 4 s | CONNECT with no CONNECT ACKNOWLEDGE |

## EN 300 403-1 in D-Modem

`frontend/dmodemd/q931.cpp` is the user side. `frontend/dmodemd/misdn_line.cpp`
connects it to the LAPD of the Linux kernel. `frontend/dmodemd/test/q931_test.cpp`
tests it. The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 4.3 Call reference | One octet, flag, global call reference | Obeys |
| 4.5.5 Bearer capability | Sends 3.1 kHz audio (A-law) or UDI. Receives speech, 3.1 kHz audio and UDI. | Obeys |
| 4.5.13 Channel identification | Sends "any channel". Receives B1 or B2. A SETUP with no channel (a waiting call) is ignored. | Obeys |
| 5.1 Outgoing call | En bloc sending with "sending complete". T303, sent two times. No overlap sending. | Obeys (no overlap sending) |
| 5.2 Incoming call | Ignores a SETUP for another MSN or bearer. Busy: RELEASE COMPLETE, cause 17. Sends ALERTING, then CONNECT and T313. A second copy of the same SETUP is ignored (added in this audit). | Obeys |
| 5.3 Clearing | T305, T308 (two times), clear collision | Obeys |
| 5.5 Restart | RESTART ACKNOWLEDGE on the global call reference. Before this audit, it was sent on the dummy call reference (length 0), and each RESTART cleared the call. Now a RESTART for the other B-channel keeps the call. | Obeys |
| 5.8.3 Call reference | Clause 5.8.3.2 | Obeys |
| 5.8.4 Message type | STATUS with cause 97 or 101 (added in this audit). INFORMATION, NOTIFY, FACILITY and USER INFORMATION are accepted and ignored. | Obeys |
| 5.8.6, 5.8.7 Elements | Refer to the list under the table | Obeys |
| 5.8.9 Layer 2 lost | Added in this audit: a call not active is cleared (cause 41 to the modem). An active call starts T309 (6 s) and asks layer 2 to come back. STATUS (cause 31) when it comes back. Cause 27 when T309 expires. | Obeys |
| 5.8.10, 5.8.11 Status | STATUS ENQUIRY answered. STATUS with the null state clears the call. D-Modem does not send STATUS ENQUIRY. | Obeys |
| 9.2 T310 | Not used (note 6 permits this) | Obeys |
| Supplementary services, more calls | Not supported | Not applicable (one modem, one call) |

**5.8.6, 5.8.7 Elements:**

- A malformed message is ignored.
- A DISCONNECT with no cause, or a RELEASE with no cause that starts the clearing, clears the call as with cause 31, and our answer has cause 96.
- An unknown element that needs comprehension gets STATUS with cause 99, and the message has no effect.
- Another unknown element gets STATUS with cause 99 after the message.
- The diagnostic is the identifier of the element (`Q931::known_ie()`, test `Q931.ElementErrors`).
- A SETUP with no bearer capability, or with an unknown element, is ignored, because other terminals on the bus can take the call.
