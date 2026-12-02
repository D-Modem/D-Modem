# UMUD 1.0: Unimodem diagnostics

This page describes the Microsoft "Unimodem Diagnostics Command
Reference Specification", version 1.0 (2 July 1998). It is our own
description. It is not a copy of the specification. The specification
is in this repository as `docs/specs/umud10.rtf` and
`docs/specs/umud10.pdf`. Microsoft lets persons reproduce and distribute
it to make hardware that complies with it. For the keys, the codes and
the compliance levels, refer to [the technical details](umud-details.md).

UMUD is not an ITU-T Recommendation. Microsoft gave earlier versions to
TIA TR-30 and to ITU-T Study Group 16. Later, ITU-T made V.59 on the
same subject.

## Summary

UMUD gives one command, `AT#UD`. The command tells the DTE how the last
data call operated, and why it stopped.

- The modem keeps a log of each call. Some events clear the log: power
  off, a hard reset, `ATZ`, `AT&F`, `ATD`, `ATA` and an automatic
  answer. A change of DTR with `&D0`, `&D1` or `&D2` does not clear the
  log.
- `#UD` is an action command. It has no parameters. It must be the last
  command on the command line.
- The modem sends one or more lines of information text, then `OK`.
  Each line has this format: `DIAG <2A4D3263 key=value ...>`.
- The keys and the values are hexadecimal numbers, unless the
  specification gives a different format.
- The keys give the call set-up, the modes, the line levels, the
  modulation and the rates, the retrains, the error control, the data
  compression, the flow control, the character counts and the cause of
  the end of the call.
- The codes of the modulation, the error control, the data compression
  and the end of the call come from V.58.

## The data call states

UMUD divides a data call into four states:

1. Call set-up: the dial tone, the dialling, the call progress tones,
   the ring and the Caller ID.
2. Negotiation: the V.25 tones, V.8 or V.8 bis, the training of the
   modulation, and the protocols such as V.42 and V.42 bis.
3. Data transfer: the bit errors, the rate renegotiations and the
   retrains.
4. Call termination: the disconnect of the protocol and of the carrier,
   the loss of carrier, and too many errors.

## Where UMUD is used

Unimodem, the modem driver of Windows, can send `AT#UD` after a data
call. Diagnostic tools of ISPs can also send it. The PC 98 and PC 99
System Design Guides of Microsoft required the command, and the tests of
the Windows Hardware Quality Labs (WHQL) examined it.

## Related standards

- [V.250](../standards/v250.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.250)): the syntax of the
  command and of the information text.
- [V.58](../standards/v58.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.58)): the codes of Tables 6 to
  9.
- [V.59](../standards/v59.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.59)): the ITU-T diagnostics
  that `AT+TMO` reads.
- [V.34](../standards/v34.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.34)): the INFO bits of key 18.
- [V.8](../standards/v8.md) ([ITU-T](https://www.itu.int/rec/T-REC-V.8)):
  the CM and JM octets of keys 4 and 5.
- [V.80](../standards/v80.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.80)): the synchronous modes of
  key 3, and in-band monitoring during a call.
- [V.90](../standards/v90.md)
  ([ITU-T](https://www.itu.int/rec/T-REC-V.90)): the PCM modulation codes
  of Table 6.

## UMUD in D-Modem

`AT#UD` gives the keys of UMUD 1.0. The code is `Modem::unimodem_diag()`
in `core/modem.cpp`. For the command, refer to [The core: technical
details](../core-details.md).
