# Japan: the technical conditions for terminal equipment

This page describes the Japanese rules for terminal equipment: the
"Ordinance concerning terminal facilities" (端末設備等規則) of the
Ministry of Internal Affairs and Communications (MIC), and the approval
of the Japan Approvals Institute for Telecommunications Equipment
(JATE). It is our own description. It is not a copy of the rules. The
MIC publishes them in Japanese:

- <https://www.soumu.go.jp/main_content/000245247.pdf>

For the requirements and the compliance of D-Modem, refer to
[the technical details](japan-details.md).

## Summary

For a modem on an analogue line, the main software rules are these:

- Automatic redial to a party that does not answer: 2 times at most in
  3 minutes after the first call. This does not apply when there are 15
  redials or less. Alarm calls are exempt.
- A terminal that checks for an answer itself must go on hook 2 minutes
  at most after the end of dialling, if no answer comes.
- Dialling is by dial pulses (10 or 20 pulses each second) or DTMF, with
  the values in the tables of the ordinance.

Japan also has its own caller ID, "Number Display" of NTT, which is not
in D-Modem.

## Where these rules are used

Each terminal on the Japanese network must obey them. D-Modem uses the
`JAPAN` record in `core/homolog_data.cpp` and `dsp/tones.cpp`.

## Related standards

- [Q.23 and Q.24](q24.md): DTMF.
- [ES 201 187](es201187.md): pulse dialling (the European rules).

## The Japanese rules in D-Modem

D-Modem does not dial again by itself. With the country `JAPAN`, it
goes on hook in 2 minutes at most, whatever `S7` is. This audit did not compare the
level and dialling tables of the ordinance with the `JAPAN` record. For
each rule, refer to [the technical details](japan-details.md#the-japanese-rules-in-d-modem).
