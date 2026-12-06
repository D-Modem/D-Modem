# E.180: technical details

This page gives the requirements of E.180 (03/1998) and the compliance
of D-Modem. For a summary, refer to [E.180](e180.md).

## The requirements

| Clause | Tone | Requirement |
|---|---|---|
| 2 | Level | Nominal -10 dBm0. Not more than -5 dBm0, not less than -15 dBm0. |
| 4 | Dial tone | A continuous tone. One frequency from 400 Hz to 450 Hz (425 Hz for a new tone), or two or three frequencies from 340 Hz to 450 Hz. |
| 5 | Ringing tone | A slow cadence: 0.67 s to 1.5 s of tone (2.5 s accepted), 3 s to 5 s of silence. 400 Hz to 450 Hz recommended, 340 Hz to 500 Hz accepted. |
| 6 | Busy and congestion tones | A fast cadence: a cycle of 300 ms to 1100 ms, tone and silence of about the same length. 400 Hz to 450 Hz recommended, 340 Hz to 500 Hz accepted. |
| 7 | Special information tone | 950 Hz, 1400 Hz and 1800 Hz (± 50 Hz), 330 ms each, then 1 s of silence |
| 8 | Call waiting tone | 400 Hz to 450 Hz |
| Supplement 2 | Each country | The real frequencies and cadences of each network |

## E.180 in D-Modem

`dsp/dp_callprog.cpp` identifies the tones. `dsp/tones.cpp` has the
tones of each country. `dsp/test/ring_tones_test.cpp` and
`dsp/test/call_tone_test.cpp` test them. The status values are the
same as on the [TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Clause | D-Modem | Status |
|---|---|---|
| 2 Level | The detector accepts a tone from about -43 dBm0 up | Obeys |
| 4 Dial tone | Four filters (330, 425, 440 and 480 Hz, each about 100 Hz wide). The filters must have 60 % of the energy for 1 s. A cadence with gaps of 1 s or less is accepted. The new test `RingTones.DialToneEachCountry` gives the dial tone of each country, and single tones from 300 Hz to 500 Hz (the range of TBR 21) in steps of 10 Hz. Before this audit, the filters were at 350, 425 and 440 Hz, and tones of 300 Hz and 500 Hz were not identified. | Obeys |
| 5 Ringing tone | Identified as sound for the `@` dial modifier. Not identified as busy (test `RingTones.RingingIsNoBusy`). | Obeys |
| 6 Busy and congestion tones | The busy and congestion tones of each country give `BUSY` (test `RingTones.BusyEachCountry`) | Obeys |
| 7 Special information tone | Three filters (950 Hz, 1400 Hz and 1800 Hz) on blocks of 10 ms. Each tone must be 200 ms to 450 ms, in the order of E.180, with gaps of 50 ms or less. This includes the tones of North America (913.8 Hz, 1370.6 Hz and 1776.7 Hz, 274 ms and 380 ms). After the third tone, the call ends with `NO CARRIER` and `+CEER` cause 31. Test: `RingTones.SpecialInformationTone`. | Obeys |
| Supplement 2 | `dsp/tones.cpp`, from the ITU list of 1 May 2010 | Obeys |
