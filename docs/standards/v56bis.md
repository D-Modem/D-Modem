# V.56 bis: the network model to test modems

This page describes ITU-T Recommendation V.56 bis (08/1995), "Network
transmission model for evaluating modem performance over 2-wire voice
grade connections". It is our own description. It is not a copy of the
Recommendation. ITU-T publishes it free of charge:

- <https://www.itu.int/rec/T-REC-V.56bis>

For the requirements and the compliance of D-Modem, refer to
[the technical details](v56bis-details.md).

## Summary

V.56 bis gives a model of a telephone connection between two modems,
to measure the performance of a modem in a laboratory. The model has:

- Local loops: cables of different lengths and gauges, with their
  attenuation and their group delay.
- The exchange and the network: the codec (G.711), the PCM links,
  digital loss pads, and the noise and the echo of the network.
- A set of test connections, from short loops to long loops with more
  impairments.

TIA-3700 (North America) and ETSI test lines (ETS 300 114 Annex C) are
models of the same type.

## Where V.56 bis is used

Modem makers use it to compare modems. D-Modem has a network simulator
for its tests (`dsp/test/netsim.cpp`, `dsp/test/loopback.h`). It has
G.711, noise, echo, a tilt, pads and robbed bits, but not the loop
models of V.56 bis.

## Related standards

- [ETS 300 114](ets300114.md): the European test lines.
- [G.711](g711.md): the codec in the model.

## V.56 bis in D-Modem

D-Modem does not have the loops of V.56 bis in its simulator. For each
item, refer to [the technical details](v56bis-details.md#v56-bis-in-d-modem).
