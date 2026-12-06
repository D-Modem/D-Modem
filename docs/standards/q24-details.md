# Q.23 and Q.24: technical details

This page gives the requirements of Q.23 and Q.24 and the compliance of
D-Modem. For a summary, refer to [Q.23 and Q.24](q24.md).

## The requirements

| Recommendation | Item | Requirement |
|---|---|---|
| Q.23 | Frequencies | Low group 697, 770, 852, 941 Hz. High group 1209, 1336, 1477, 1633 Hz. Tolerance ± 1.8 %. |
| Q.23 | Digits | 1 to 9, 0, `*`, `#`, and A to D with 1633 Hz |
| Q.24 | Frequency | Operate within ± 1.5 %. Do not operate outside ± 3.5 %. |
| Q.24 | Twist | The values of each Administration. Typical: the high tone up to 4 dB above to 8 dB below the low tone. |
| Q.24 | Times | Operate on a digit of 40 ms or more. Do not operate on a digit shorter than about 20 ms. A pause of 40 ms or more separates two digits. |
| Q.24 | Speech | Few false digits from speech (the Annex gives a test with speech tapes) |

## Q.23 and Q.24 in D-Modem

The code is `dsp/dsp_util.cpp` (`DtmfGen`, `DtmfDetect`). The test is
`dsp/test/dtmf_test.cpp`. The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Q.23 Frequencies and digits | The exact frequencies. The 16 digits. | Obeys |
| Q.24 Frequency | Goertzel filters on blocks of 205 samples (39 Hz bins) | Not measured |
| Q.24 Twist | +10.5 dB to -10.5 dB, which includes +4 dB to -8 dB (test `Dtmf.Twist`) | Obeys (Q.24 example values) |
| Q.24 Times | Two blocks of 25.6 ms. A digit of 41 ms to about 75 ms can be missed. | Partly (refer to [ES 201 235](es201235-details.md#es-201-235-in-d-modem)) |
| Q.24 Speech | 70 % of the energy must be in the two tones | Not measured |
