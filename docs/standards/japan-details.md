# Japan: technical details

This page gives the Japanese rules that apply to the software of a
modem, and the compliance of D-Modem. For a summary, refer to
[Japan](japan.md).

## The Japanese rules in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Rule | D-Modem | Status |
|---|---|---|
| Automatic redial: 2 times in 3 minutes | The modem does not dial again by itself | Not applicable |
| On hook 2 minutes after dialling with no answer | `S7` (default 60 s) ends the call with `NO CARRIER` or `NO ANSWER`. With the country `JAPAN`, the modem uses 120 s when `S7` is more (`core/national.cpp`). Test `Core.NationalRules`. | Obeys |
| Dial pulses | 10 pulses each second, 34 ms make and 66 ms break (`JAPAN` record, `S8` 2 s) | Not measured (against the tables of the ordinance) |
| DTMF | The common DTMF generator | Not measured (against the tables of the ordinance) |
| Tones | `JAPAN` in `dsp/tones.cpp`: 400 Hz dial tone, busy tone 0.5 s on and 0.5 s off | Obeys |
| Number Display (caller ID) | Not supported | Gap |
