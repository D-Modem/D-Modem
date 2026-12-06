# I.460: technical details

This page gives the requirements of I.460 for rate adaption, and the
compliance of D-Modem. For a summary, refer to [I.460](i460.md).

## The requirements

| Clause | Item | Requirement |
|---|---|---|
| 3.2 | 8 kbit/s | Bit 1 of each octet carries the stream. Bits 2 to 8 are 1. |
| 3.2 | 16 kbit/s | Bits 1 and 2 |
| 3.2 | 32 kbit/s | Bits 1 to 4 |
| 3.2 | Bit order | Bit 1 is the first bit of the octet on the line |
| 4 | Other rates | Go to 8, 16 or 32 kbit/s first (for example RA1 of V.110) |

## I.460 in D-Modem

The status values are the same as on the
[TBR 21 page](tbr21-details.md#tbr-21-in-d-modem).

| Item | D-Modem | Status |
|---|---|---|
| 8, 16, 32 kbit/s | `dsp/v110.cpp` (RA2), bits from the most significant bit of each octet; the other bits 1 | Obeys |
| Bit order | The most significant bit is the first bit, as in RFC 4040. The mISDN line reverses the bits of each octet for the card. (`dsp/dp_clear.cpp`, `frontend/dmodemd/misdn_line.h`) | Obeys |
| Tests | `dsp/test/v110_osmo_test.cpp` against the V.110 of Osmocom | Obeys |
