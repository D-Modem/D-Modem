# ES 200 778: technical details

This page gives the terminal requirements of ES 200 778 part 1 (V1.2.2,
2002-11) and the compliance of D-Modem. For a summary, refer to
[ES 200 778](es200778.md). The clause numbers are the clause numbers of
part 1.

## The physical layer – ES 200 778/2002 § 4.1

| Clause | Item | Requirement |
|---|---|---|
| 4.1.3, 4.1.4 | AC and DC load | An optional load during the reception |
| 4.1.5.1 | Frequencies | Mark 1300 Hz ± 1.5 %, space 2100 Hz ± 1.5 % |
| 4.1.5.2 | Rate | 1200 bit/s ± 1 % |
| 4.1.5.3 | Levels | -8 dBV to -36 dBV, a twist of 6 dB at most between mark and space |
| 4.1.5.4 | Other signals | Correct reception with other signals from 300 Hz to 3400 Hz 25 dB below the FSK |

## The timing – ES 200 778/2002 § 4.1.6, 4.2.4

| Clause | Item | Requirement |
|---|---|---|
| 4.1.6.1 | Start | Ready for the FSK 45 ms after a DT-AS (TD), or 500 ms after an RP-AS or a first ring pattern (TR) |
| 4.1.6.2 | End | Back to the idle state 150 ms after the FSK (Tres) |
| 4.1.6.3 | No channel seizure | Back to the idle state 2.15 s after the alerting signal |
| 4.1.6.4 | No message type | Back to the idle state 2.15 s after the channel seizure |
| 4.1.6.5 | Loss of the signal | Back to the idle state 150 ms after the FSK goes below -50 dBV |
| 4.1.6.6 | A ring signal | Out of the reception 150 ms after a ring burst |

## The alerting signals – ES 200 778/2002 § 4.2

| Clause | Signal | Requirement |
|---|---|---|
| 4.2.3.1 | DT-AS | 2130 Hz and 2750 Hz ± 0.5 %, -9 dBV to -40 dBV for each tone (-4 dBV in some networks), a twist of 6 dB at most, 100 ± 10 ms. Detection with other signals 25 dB below it. |
| 4.2.3.2 | RP-AS | 25 Hz or 50 Hz, 30 V rms to 90 V rms, 200 ms to 300 ms |
| 4.2.1.2 | First ring pattern | Ring pulses of 350 ms to 1200 ms. Gaps in the pattern of 450 ms at most. |

## The data link layer – ES 200 778/2002 § 5

| Clause | Item | Requirement |
|---|---|---|
| 5.1 | Channel seizure | 300 bits, 0 and 1 in turn, 0 first |
| 5.2 | Mark signal | 180 ± 25 or 80 ± 25 bits |
| 5.3 | Message type | Each type of EN 300 659-3 table 1 |
| 5.4 | Message length | 3 to 255 octets |
| 5.5 | Checksum | Accept a good checksum. Identify a bad or a missing checksum. |
| 6 | Presentation layer | Interpret the mandatory parameters of each service that the terminal supports |

## DTMF caller ID (Annex A)

Annex A gives the DTMF information transfer (DIT) state: the terminal
enters it at the alerting signal, and receives the DTMF digits with the
loads and the detection of ES 201 235. It leaves it at the `C` code or
after a timeout.

## ES 200 778 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 4.1.3, 4.1.4 Loads | The DAA | Hardware |
| 4.1.5.1, 4.1.5.2 Frequencies and rate | The V.23 demodulator of `CidFsk` (`dsp/dsp_glue.cpp`) | Obeys |
| 4.1.5.3 Levels and twist | The level in dBV depends on the DAA | Not measured |
| 4.1.6.1 Start, after a first ring | The receiver starts at the first ring pulse (`Modem::ring()`) | Obeys |
| 4.1.6.1 Start, after a DT-AS | No DT-AS detector on hook. The receiver runs all the time on a host that gives the idle audio, and after a line reversal. | Partly |
| 4.1.6.2 to 4.1.6.5 End and timeouts | The receiver stops at the end of a message, 5 s after the end of the first ring or at the second ring (after a ring), or after 5 s (after a line reversal). It does not stop 2.15 s after the alerting signal. | Partly (longer timeouts; no effect on the line) |
| 4.1.6.6 A ring signal | The receiver continues during the ring signal | Not measured |
| 4.2.3.2 RP-AS | A ring pulse of 200 ms starts the receiver | Not measured |
| 5.1, 5.2 Channel seizure and mark signal | Not necessary: the receiver needs 10 mark bits before the first start bit | Obeys |
| 5.3 Message type | 0x80 (and 0x04, the SDMF of North America) only. 0x82, 0x86 and 0x89 are not identified. | Does not obey |
| 5.4 Message length | Up to 255 octets | Obeys |
| 5.5 Checksum | A bad checksum drops the message. The modem gives no report of it. | Obeys |
| 6 Presentation layer | Date and time, number, name and the reasons for their absence | Obeys (caller ID) |
| Annex A DTMF | Refer to [EN 300 659](en300659-details.md#en-300-659-in-d-modem) | Obeys |
