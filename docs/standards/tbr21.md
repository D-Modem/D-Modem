# TBR 21: attachment of terminals to the analogue PSTN in Europe

This page describes ETSI TBR 21 (January 1998), "Terminal Equipment
(TE); Attachment requirements for pan-European approval for connection
to the analogue Public Switched Telephone Networks (PSTNs) of TE
(excluding TE supporting the voice telephony justified case service) in
which network addressing, if provided, is by means of Dual Tone Multi
Frequency (DTMF) signalling". It is our own description. It is not a
copy of the standard. ETSI publishes the standard free of charge:
<https://www.etsi.org/deliver/etsi_tbr/001_099/021/01_60/tbr_021e01p.pdf>.
For the limits and the compliance of D-Modem, refer to
[the technical details](tbr21-details.md).

## Summary

TBR 21 gives one set of rules for a terminal on an analogue telephone
line in each country of the European Union. Before TBR 21, each country
had its own rules (refer to [ETS 300 001](ets300001.md)). A modem that
obeys TBR 21 can get one approval for all these countries. The EU
decision 98/482/EC made TBR 21 the common technical regulation, with
the name CTR 21.

TBR 21 applies to terminals that are not voice telephones and that dial
with DTMF. Modems, fax machines and alarm diallers are examples.

TBR 21 has rules for these items:

- The connector (an RJ11 plug or socket, contacts 3 and 4).
- The on-hook state: the DC resistance, the impedance to the ring
  signal and the response to the ring signal.
- The change from on hook to off hook: the loop current must increase
  quickly.
- The off-hook state: the DC voltage and current, the impedance (the
  return loss against the complex reference impedance ZR) and the
  balance about earth.
- The transmit level: a mean level of -9.7 dBV at most, a peak of
  5 V at most, and limits on the spectrum below and above the voice
  band.
- The dialling: the time before blind dialling, the dial tone that the
  modem must identify, and the DTMF frequencies, levels and times.
- Repeated call attempts: 5 s at least between two automatic attempts,
  and 15 repeat attempts at most.
- The change from off hook to on hook.

TBR 21 has no rules for safety or for EMC. Other directives cover
them.

## Where TBR 21 is used

TBR 21 applies to each modem with a connection to an analogue line in
Europe. Most of the rules are for the line interface (the DAA) of the
hardware. Some rules are for the software: the transmit level, the
dialling and the repeated call attempts. Other countries (for example,
Estonia, Iceland and Turkey) also use the TBR 21 parameters.

Many DAA chips (for example, the Silicon Labs Si3056) have a TBR 21
setting. With this setting, the DAA limits the DC current and uses the
complex impedance ZR.

## Related standards

- [ES 203 021](es203021.md): the update of TBR 21. New approvals use
  ES 203 021.
- [ETS 300 001](ets300001.md): the national requirements before TBR 21.
- [ES 201 235](es201235.md): DTMF transmitters and receivers.
- [ETS 300 114](ets300114.md): the requirements and tests for the
  modem functions on the PSTN.
- [V.25](v25.md) ([ITU-T](https://www.itu.int/rec/T-REC-V.25)): the
  answer and call tones.

## TBR 21 in D-Modem

`core/homolog_data.cpp` has the country `CTR21EUROPE` (`AT+GCI` and
`dmodemd -c CTR21EUROPE`). With this country, `dmodemd` sets the Si3056
DAA of a USB modem to the TBR 21 row of its datasheet
([hardware-details.md](../hardware-details.md)). D-Modem obeys most of the software rules. These items
do not obey TBR 21 or are not tested:

- Blind dialling (`ATX0`, `ATX1`, `ATX3`) starts 2 s after off hook.
  TBR 21 requires 2.7 s at least.
- The dial tone detector has filters at 350 Hz, 425 Hz and 440 Hz only.
  TBR 21 tests with a tone from 300 Hz to 500 Hz.
- D-Modem has no limit for repeated call attempts. The modem does not
  repeat a call by itself. Thus, this rule applies only if a future
  feature adds automatic redial.

For each rule, refer to [the technical details](tbr21-details.md#tbr-21-in-d-modem).
