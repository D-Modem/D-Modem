# V.14: technical details

This page gives the requirements of V.14 and the compliance of D-Modem.
For a summary, refer to [V.14](v14.md).

## The requirements

| Clause | Item | Requirement |
|---|---|---|
| 3 | Characters | 8, 9, 10 or 11 bits with the start and stop bits |
| 4.1 | Idle | Stop bits (binary 1) between characters |
| 4.2 | Overspeed | Accept a DTE up to 1 % fast (basic) or 2.3 % fast (extended). Delete one stop bit in 8 characters at most (4 in extended). |
| 4.3 | Underspeed | Accept a DTE up to 2.5 % slow |
| 5 | Receiver | Put a deleted stop bit back. Give the characters to the DTE at the nominal rate. |
| 6 | Break | Send a break as 2M + 3 bits of zero, or more. Give a received break of 2M + 3 zeros to the DTE as a break. |

## V.14 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 3 Characters | 10 bits (8N1). `+ICF` is accepted, but the modem always uses 8N1 on the line. | Obeys (8N1) |
| 4.1 Idle | Ones between characters | Obeys |
| 4.2, 4.3 Overspeed and underspeed | A pty gives bytes, not bits at a rate. The modem sends each character at the rate of the line. | Not applicable (pty) |
| 5 Receiver | Characters go to the pty as bytes. A space where a stop bit should be is the start bit of the next character: the far modem deleted that stop bit, and the receiver restores it (`take_char()` in `link/hdlc.cpp`, tests `Link.AsyncDeletedStopBits`, `Link.AsyncDeletedStopBitsExtended` and `Link.AsyncDeletedStopBitsEveryOther`: 1 stop bit deleted in 8, in 4, and in 2 with an extra stop bit after it). | Obeys |
| 6 Break | No break from the DTE (`\K` is accepted but has no effect). A break from the line is not given to the DTE. | Gap |
