# FCC Part 68 and TIA-968: the USA

This page describes 47 CFR Part 68, "Connection of terminal equipment
to the telephone network", of the Federal Communications Commission
(FCC), and TIA-968, the technical criteria that the Administrative
Council for Terminal Attachments (ACTA) adopted for Part 68 in 2001. It
is our own description. It is not a copy of the rules. Part 68 is free:

- <https://www.ecfr.gov/current/title-47/chapter-I/subchapter-B/part-68>
- The technical criteria before 2001 (§ 68.308 to § 68.318):
  <https://www.govinfo.gov/content/pkg/CFR-2000-title47-vol3/pdf/CFR-2000-title47-vol3-part68.pdf>

TIA sells TIA-968. This page uses the values of the old § 68.308 to
§ 68.318, which TIA-968 kept.

For the requirements and the compliance of D-Modem, refer to
[the technical details](part68-details.md).

## Summary

Part 68 keeps terminal equipment from causing harm to the network. For
a modem, the main rules are these:

- The data signal is not more than -9 dBm, as a mean over 3 s. The
  user cannot set a higher level.
- DTMF is not more than 0 dBm.
- When the modem answers, it sends and receives no data for 2 s (the
  billing delay). The answer tone is permitted.
- On hook, the modem sends not more than -55 dBm.
- An automatic dialler makes 2 attempts at most to one number (15 if it
  detects busy and reorder tones), then waits 60 minutes. A dialler
  under the control of a computer is not included.
- The hardware rules: ringer equivalence (REN), surge, hook switch,
  isolation and the label.

## Where Part 68 is used

Each terminal on the US network must obey it. Canada uses the same
criteria ([CS-03](cs03.md)). D-Modem uses the `USA` record in
`core/homolog_data.cpp` for the USA and Canada.

## Related standards

- [CS-03](cs03.md): Canada.
- [K.21](k21.md): surges, for the hardware.
- [V.25](v25.md): the answer tone and the silence before it.

## Part 68 in D-Modem

D-Modem obeys the signal levels and the billing delay with its default
settings. It does not dial again by itself. The hardware rules are for
the line interface boards. For each rule, refer to
[the technical details](part68-details.md#part-68-in-d-modem).
