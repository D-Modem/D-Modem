# G.168: technical details

This page gives the requirements for the disabling of the echo
cancellers (G.168 clause 7 and G.165 clause 4) and the compliance of
D-Modem. For a summary, refer to [G.168](g168.md).

## The requirements

| Item | Requirement |
|---|---|
| Tone | 2100 Hz ± 21 Hz |
| Level | From -6 dBm0 down to -31 dBm0 the tone must disable the canceller. Below -36 dBm0 it must not. |
| Phase reversals | 180° ± 25°, each 450 ms ± 25 ms. A canceller must not stop on a tone without phase reversals. |
| Time to disable | The canceller stops 1 s at most after the start of the tone |
| Hold | The canceller stays off while the signal is above about -36 dBm0 |
| Enable again | The canceller starts again after 250 ms ± 150 ms below the hold level. Thus, a gap of 100 ms or less in the modem signal keeps it off. |

## G.168 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| Tone and phase reversals | ANSam with a reversal each 450 ms ([V.25](v25-details.md), [V.8](v8-details.md)) | Obeys |
| Level | The answer tone at the transmit level of the modem | Obeys |
| Gaps | After the answer tone, the modem waits 75 ms (`ANS_GAP_MS`, V.25) before its modulation. This is less than 100 ms. The gaps in the later handshakes of V.34 and V.90 are not measured. | Partly (not measured after the answer tone) |
| Phase reversals for V.32 and V.22 bis | V.32 does not need them. It has its own echo canceller and the network canceller can stay on. | Obeys |
| The network canceller is not disabled | A canceller that does not obey G.168 can damage V.34 and V.90. D-Modem cannot detect this. | Not applicable (network) |
