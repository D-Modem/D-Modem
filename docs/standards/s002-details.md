# AS/CA S002: technical details

This page gives the rules of AS/CA S002:2010 that apply to the software
of a modem, and the compliance of D-Modem. For a summary, refer to
[AS/CA S002](s002.md).

## The requirements

| Clause | Item | Requirement |
|---|---|---|
| 5.3.5.3.1 | Auto answer | Off hook 2 s at least after the start of the ring signal (should). 5.5 s with caller ID, 15 s at most (recommended). |
| 5.3.5.3.2 | Answer signal | A voice message, or 2100 Hz ± 15 Hz for 2.6 s to 6 s at -7 dBm to -13 dBm, or a tone that is not a network tone |
| 5.3.5.4.1 | Blind dialling | 2.7 s at least after seizure (6 s at most recommended) |
| 5.3.5.5 | Repeated calls | 5 s off line between attempts. 15 attempts at most. Not the same sequence again. |
| 5.4.2.3 | Data level | -10 dBm at most, mean over 1 minute, 300 Hz to 3.4 kHz (not DTMF and tones) |
| 5.5.1.9 | DTMF | Q.23 frequencies ± 1.5 %. Each tone -5 dBm to -22 dBm. High tone 2 dB ± 2 dB above the low tone. Rise time 5 ms. Distortion 20 dB down. 50 ms of tone and 70 ms of pause at least. |
| 5.5.1.8 | Pulse dialling | Not recommended |

## S002 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 5.3.5.3.1 Auto answer | The first `RING` comes 2.5 s after the start of the ring signal. `S0=1` answers then. With caller ID (`+VCID=1`), the user must set `S0=2` or more for 5.5 s. | Obeys (2 s); the user sets `S0` for 5.5 s |
| 5.3.5.3.2 Answer signal | 2100 Hz for 3.3 s (`ANS_TONE_MS`), or ANSam | Obeys (frequency, time); Not measured (level in dBm) |
| 5.3.5.4.1 Blind dialling | 2.7 s (`BLIND_MS` in `dsp/dp_callprog.cpp`), or `S6` seconds if `S6` is more than 2. Before this audit, 2 s. | Obeys |
| 5.3.5.5 Repeated calls | The modem does not dial again by itself. For the calls of the DTE, it applies 5 s between attempts and 15 attempts at most (`DELAYED`, `BLACKLISTED`). | Obeys |
| 5.4.2.3 Data level | -10 dBm0 in Australia (`S91`, the national rules: -10 dBm0 or lower). At a DAA gain of 0 dB, this is about -11 dBm. | Obeys (in dBm0); Not measured (dBm) |
| 5.5.1.9 DTMF levels and twist | -9.5 dBm0 and -11.5 dBm0: the high tone 2 dB higher | Obeys (twist); Not measured (dBm) |
| 5.5.1.9 DTMF timing | `S11` (default 100 ms tone, 100 ms pause). With the country `AUSTRALIA`, the modem uses 70 ms when `S11` is less (`core/national.cpp`), thus 70 ms of tone and pause at least. Test `Core.NationalRules`. | Obeys |
| 5.5.1.8 Pulse dialling | `ATDP` is available, with the `AUSTRALIA` times | Obeys |
