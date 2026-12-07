# RFC 4733 and RFC 4734: technical details

This page gives the requirements of RFC 4733 and RFC 4734, and the
compliance of D-Modem. For a summary, refer to [RFC 4733](rfc4733.md).

## The event packet

| Field | Bits | Meaning |
|---|---|---|
| event | 8 | The event code |
| E | 1 | The end of the event |
| R | 1 | Reserved, 0 |
| volume | 6 | The power level in -dBm0 (0 to 63). 0 for an event that has no volume. |
| duration | 16 | The duration from the timestamp, in timestamp units |

## The events of D-Modem

| Event | Direction | D-Modem |
|---|---|---|
| 0 to 15 (DTMF) | In | Played as DTMF tones, at the volume of the packet |
| 16 (hook flash) | Out | `AT+VTS=!` in voice mode: event 16 for the flash time, with no audio |
| 16 (hook flash) | In | Logged and ignored: no signal on a line stands for it |
| 32 to 35 (ANS, /ANS, ANSam, /ANSam) | In | Played as their tones, with the phase reversals and the 15 Hz modulation |
| 34 (ANSam) | Out | With V.150.1: the answer tone of the answerer, at -12 dBm0 |
| 36 and other RFC 4734 tones | In | Played as their tones, or logged if the audio has the signal |

## Telephone events in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | Requirement | D-Modem | Status |
|---|---|---|---|
| 2.4.1, 3 | `telephone-event/8000` with `a=fmtp` of the events | `0-16`, or `0-16,32-35` with V.150.1 | Obeys |
| 2.4.1 | Without `a=fmtp`, the receiver uses 0 to 15 | The receiver takes each event that it knows | Obeys |
| 2.5.1.1 | The marker bit on the first packet of an event | Hook flash and ANSam | Obeys |
| 2.5.1.2 | All the packets of an event have the timestamp of its start. The duration increases. | Each 20 ms | Obeys |
| 2.3.4 | Volume 0 for an event that has no volume | 0 for the hook flash, 12 for ANSam | Obeys |
| 2.5.1.3 | A long event: a packet with duration 0xFFFF and no E bit, then a new segment at the end of the last, with no marker bit | ANSam (`relay_frame()`). The hook flash is shorter than 0xFFFF samples. | Obeys (fixed in batch F) |
| 2.5.1.4 | The last packet of each event and of each segment goes three times | `EV_ENDS` = 3, one in each 20 ms | Obeys |
| 2.5.1.5 | No audio while the event goes | The hook flash and ANSam replace the audio | Obeys |
| 2.5.2 | The receiver ignores the packets that it has, and plays the event to its end | `EventPlayer`. A new segment of the same event continues the tone in its phase. | Obeys (fixed in batch F) |
| 2.5.1.3.1 | Events in RFC 2198 redundancy: a shorter segment | D-Modem does not put its events in redundancy. A copy of an event in the redundancy of the far end is not played. | Not applicable |
