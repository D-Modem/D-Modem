# V.56 bis: technical details

This page gives the items of the V.56 bis model and the compliance of
the D-Modem simulator. For a summary, refer to [V.56 bis](v56bis.md).

## The model

| Item | Content |
|---|---|
| Local loops | Cables (for example 0.4 mm and 0.5 mm) of 0 km to about 5 km, with bridged taps. Their attenuation and group delay against the frequency. |
| Codec | G.711 (μ-law or A-law), with its quantization noise |
| Network | Digital loss pads, PCM links, robbed bits (T1), noise, frequency offset |
| Echo | The hybrid echo at each end |
| Test connections | A table of combinations, from good to bad |

## V.56 bis in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem simulator | Status |
|---|---|---|
| Local loops | A tilt (`LoopbackConfig::tilt`) and a band limit. No cable models of V.56 bis. | Gap |
| Codec | G.711 μ-law and A-law, at 8000 Hz | Obeys |
| Network | Pads (`NET_PAD`), robbed bits (`NET_RBS`), noise, clock offsets, slips | Obeys |
| Echo | Near and far echoes | Obeys |
| Test connections | The tests use their own lines. There is no table of V.56 bis connections. | Gap |
