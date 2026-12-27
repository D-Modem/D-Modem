# UMUD 1.0: technical details

This page gives the command format, the keys, the code tables and the
compliance levels of the Unimodem Diagnostics Command Reference
Specification 1.0. For a summary, refer to [UMUD 1.0](umud.md). The
numbers in parentheses are the table numbers of the specification.

## The status of a key or a code

Each key and each code has a status. The status tells which
implementations must give it.

| Status | Meaning |
|---|---|
| Req08 | Mandatory for version 0.8 and later |
| Req09 | Mandatory for version 0.9 and later |
| Req10 | Mandatory for version 1.0 and later |
| ReqIF | Mandatory only if the DCE has the related function |
| Rec10 | Recommended for all implementations |

Versions 0.8 and earlier had no mandatory items.

## The command and the response

- `AT#UD` is an action command. It has no parameters, and it must be
  the last command on the line.
- The response is one or more lines of information text, then the final
  result code `OK`. Each line starts and ends with `<CR><LF>`, as in
  V.250. S3 and S4 can change these characters.
- If only one result is useful, the modem can send one line. For
  example, if the call set-up failed, the modem can send only that
  result.
- The specification does not give the response to `AT#UD=?`. The modem
  should send `ERROR` to it.
- Some operating systems cannot read many lines that come quickly. The
  modem can wait, for example 10 ms, between the lines.

### The line format

`DIAG <token key=value [key=value] ...>`

| Item | Characters | Octets (hexadecimal) |
|---|---|---|
| `DIAG` and a space | 5 | 44 49 41 47 20 |
| `<` | 1 | 3C |
| Token `2A4D3263` | 8 | 32 41 34 44 33 32 36 33 |
| Space | 1 | 20 |
| Key | 1 or 2 hexadecimal digits | |
| `=` | 1 | 3D |
| Value | Refer to Table 1 | |
| `>` | 1 | 3E |

- All values are hexadecimal numbers, unless Table 1 gives a different
  type.
- Convert the decimal values of V.58 to hexadecimal.
- Send the most significant digit first. You can delete the leading
  zeros.

### The log

The modem keeps the results of each call until one of these events:

1. Power off (for example, the DCE goes to state D1, D2 or D3).
2. A hard reset (for example, DTR goes off with `&D3`, or a reset
   button).
3. A soft reset: `ATZ` or `AT&F`.
4. An `ATD` command.
5. An `ATA` command.
6. An automatic answer (S0 is more than 0 and the modem detects a
   ring).

A change of DTR (circuit 108.2) with `&D0`, `&D1` or `&D2` does not
clear the log. If the DTE sends `ATZ` during a call, the modem should
record the value 52 (DteResetCommand) in key 60.

### Monitoring during a call

The command is for use after the call. But the codes let a modem
respond before the first call and during a call. For example, key 60
has a value for "the call is in progress". The DTE can monitor a call
in two ways:

- Go to the on-line command state, send `AT#UD`, read the response,
  then send `ATO`.
- Use the in-band messages of V.80. Each response line is then one
  extended in-band message.

## Table 1: the keys

| Key | Value | Status | Description |
|---|---|---|---|
| 0 | 2 digits | Req08 | Revision of the specification, digit.digit (10 is 1.0) |
| 1 | Table 2 | Req08 | Call set-up result |
| 2 | Table 3 | Req09 | Multimedia mode |
| 3 | Table 4 | Req09 | DTE-DCE interface mode |
| 4 | String | Rec10 | V.8 CM octets, in quotes, as in Annex A of V.25 ter |
| 5 | String | Rec10 | V.8 JM octets, in quotes, as in Annex A of V.25 ter |
| 6 to F | | | Reserved for call negotiation reports |
| 10 | 0 to 2F | Req08 | Receive signal level, in -dBm (0 to 43) |
| 11 | 0 to 1F | Req08 | Transmit signal level, in -dBm (for example, 0 to 17) |
| 12 | 0 to 64 | Req08 | Estimated noise level, in -dBm (for example, 10 to 90) |
| 13 | 0 to FF | Rec10 | Normalized mean squared error. 100 (64 hexadecimal) is the minimum distance between symbols |
| 14 | 0 to 3F | Rec10 | Near echo loss, in dB (note 4) |
| 15 | 0 to 3F | Rec10 | Far echo loss, in dB (note 4) |
| 16 | 0 to 3F | Rec10 | Far echo delay, in ms (note 4) |
| 17 | 0 to FFF | Rec10 | Round trip delay, in ms (note 4) |
| 18 | Table 5 | Rec10 | V.34 INFO bits (note 4) |
| 19 to 1F | | | Reserved for modulation set-up and training reports (note 5) |
| 20 | Table 6 | Req08 | Transmit carrier negotiation result (note 6) |
| 21 | Table 6 | Req08 | Receive carrier negotiation result (note 6) |
| 22 | 0 to 1F40 | Req08 | Transmit symbol rate (0 to 8000), in symbols/s |
| 23 | 0 to 1F40 | Req08 | Receive symbol rate (0 to 8000), in symbols/s |
| 24 | 0 to FA0 | Rec10 | Transmit carrier frequency (0 to 4000), in Hz (note 7) |
| 25 | 0 to FA0 | Rec10 | Receive carrier frequency (0 to 4000), in Hz (note 7) |
| 26 | 0 to FA00 | Req08 | Initial transmit data rate (0 to 64000), in bit/s |
| 27 | 0 to FA00 | Req08 | Initial receive data rate (0 to 64000), in bit/s |
| 28 to 2F | | | Reserved |
| 30 | 0 to FF | Rec10 | Number of temporary carrier losses |
| 31 | 0 to FF | Rec10 | Number of carrier rate renegotiations |
| 32 | 0 to FF | Req08 | Number of carrier retrains requested |
| 33 | 0 to FF | Req08 | Number of carrier retrain requests granted |
| 34 | 0 to FA00 | Req08 | Final transmit data rate, in bit/s |
| 35 | 0 to FA00 | Req08 | Final receive data rate, in bit/s |
| 36 to 3F | | | Reserved |
| 40 | Table 7 | Req08 | Error control negotiation result |
| 41 | 0 to 400 | Req09 | Error control frame size, in octets |
| 42 | 0 to FF | Req09 | Error control link timeouts in transmission |
| 43 | 0 to FF | Req09 | Error control link NAKs received |
| 44 | Table 8 | Req08 | Data compression negotiation result |
| 45 | 0 to 800 | Rec10 | Data compression dictionary size, in octets |
| 46 to 4F | | | Reserved |
| 50 | 0 to 2 | Req10 | Transmit flow control: 0 off, 1 DC1/DC3, 2 circuits 106/133 |
| 51 | 0 to 2 | Req10 | Receive flow control: 0 off, 1 DC1/DC3, 2 circuits 106/133 |
| 52 | 0 to FFFFFFFF | Req10 | Characters received from the DTE (note 8) |
| 53 | 0 to FFFFFFFF | Req10 | Characters sent to the DTE (note 8) |
| 54 | 0 to FFFF | Req10 | Transmit characters lost (overrun from the DTE) (note 9) |
| 55 | 0 to FFFF | Req10 | Receive characters lost (overrun to the DTE) (note 9) |
| 56 | 0 to FFFFFFFF | Req09 | Transmit I frames, with error control (note 8) |
| 57 | 0 to FFFFFFFF | Req09 | Receive I frames, with error control (note 8) |
| 58 | 0 to FFFF | Req09 | Transmit I frame errors, with error control (note 9) |
| 59 | 0 to FFFF | Req09 | Receive I frame errors, with error control (note 9) |
| 5A to 5F | | | Reserved |
| 60 | Table 9 | Req08 | Cause of the end of the call |
| 61 | 0 to FF | ReqIF | Number of call waiting events |
| 62 to 7F | | | Reserved for later versions of the specification |
| 80 to FF | | | Reserved for keys of the manufacturer |

### The notes to the tables

1. The modem can wait between the lines (refer to "The command and the
   response").
2. Some codes apply only to data calls (for example, data compression).
   Some codes apply only to the calling modem (for example, busy). Some
   codes apply only to the answering modem (for example, the calling
   tone).
3. Tables 1 to 4 do not come from V.58. Table 5 comes from V.34. Tables
   6 to 9 come from V.58.
4. The specification does not tell which levels and delays a DCE must
   measure. The DCE must give each value that it can measure or
   control.
5. Later versions can add keys for PCM modems (V.90).
6. The specification does not tell which modulations a DCE must have.
   For each modulation that the DCE has, it must give the correct code
   of Table 6.
7. The carrier frequency has no meaning for PCM. The DTE can ignore
   it.
8. On a long call, a counter can reach its maximum value. The DCE can
   then start again from 0, and the DTE must monitor this. The DCE can
   also keep longer counters. A 24-bit character counter overflows in
   about 40 minutes at 56000 bit/s. A 32-bit counter overflows in a
   little more than one week.
9. The DCE can keep these error counters at 16 bits. Then the counter
   stops at its maximum value. The DCE can also keep longer counters.
   Key 54 counts each character that the DTE sends when the transmit
   buffer is full (after XOFF or after CTS, circuit 106, goes off). Key
   55 counts each character that comes from the line when the receive
   buffer is full (after XOFF or after RTS/RTR, circuit 133, goes off
   at the DTE). Key 55 also counts the losses when the DTE port rate is
   lower than the data rate on the line.
10. Fax detection: refer to code 42 of Table 9.

## Table 2: the call set-up result (key 1)

| Code | Status | Description |
|---|---|---|
| 0 | Req08 | No previous call (the log is clear) |
| 1 | Req08 | No dial tone |
| 2 | Rec10 | Reorder signal: the network is busy |
| 3 | Req08 | Busy signal |
| 4 | Req10 | No signal that the modem knows |
| 5 | Rec10 | Voice, if this is a voice modem (for example, V.253) in voice mode (for example, `+FCLASS=8.0`) |
| 6 | ReqIF | Text telephone signal (V.18) |
| 7 | Req08 | Data answer signal (for example, V.25 ANS or V.8 ANSam) |
| 8 | Req10 | Data calling signal (for example, V.25 CT or V.8 CI) |
| 9 | Req10 | Fax answer signal (for example, T.30 CED or DIS) |
| A | Req10 | Fax calling signal (for example, T.30 CNG) |
| B | ReqIF | V.8 bis signal |
| C to F | | Reserved |

## Table 3: the multimedia mode (key 2)

| Code | Status | Description |
|---|---|---|
| 0 | Req09 | Data only |
| 1 | Req09 | Fax only |
| 2 | ReqIF | Voice only, if the modem has a voice mode (for example, V.253 or IS-101) |
| 3 | | VoiceView |
| 4 | | ASVD, V.61 |
| 5 | | ASVD, "V.34Q" |
| 6 | | DSVD, Multi-Tech |
| 7 | | DSVD, 1.2 |
| 8 | | DSVD, V.70 |
| 9 | ReqIF | Video telephone, H.324 |
| A | ReqIF | A different V.80 call |
| B to F | | Reserved |

## Table 4: the DTE-DCE interface mode (key 3)

| Code | Status | Description |
|---|---|---|
| 0 | Req09 | Asynchronous data |
| 1 | Req09 | V.80 transparent synchronous mode |
| 2 | Req09 | V.80 framed synchronous mode |
| 3 to F | | Reserved |

## Table 5: the V.34 INFO bits (key 18)

Key 18 applies only to V.34 and V.90 calls. All the bits have the
status Rec10.

| Bits of key 18 | Source bits |
|---|---|
| 31 to 30 | INFO0 bit 20, then 0 |
| 29 to 20 | INFOc bits 79 to 88 |
| 19 to 16 | The pre-emphasis field of INFOc for the selected symbol rate: bits 26 to 29, 35 to 38, 44 to 47, 53 to 56, 62 to 65 or 71 to 74 |
| 15 to 12 | INFOa bits 26 to 29 |
| 11 to 10 | MP bit 50, then 0 |
| 9 to 0 | INFOa bits 40 to 49 |

## Table 6: the modulation (keys 20 and 21)

This table comes from gstnModulationSchemeActive (V.58 3.7.2).

| Code | Status | Modulation |
|---|---|---|
| 0 | Req10 | V.17 (G3 fax) |
| 1 | Req10 | V.21 |
| 2 | Req10 | V.22 |
| 3 | Req10 | V.22 bis |
| 4 | ReqIF | V.23, constant carrier (1200/75) |
| 5 | ReqIF | V.23, switched carrier (half duplex) |
| 6 | ReqIF | V.26 bis |
| 7 | ReqIF | V.26 ter |
| 8 | Req10 | V.27 ter (G3 fax) |
| 9 | Req10 | V.29 half duplex (G3 fax) |
| A | Req08 | V.32 (it is difficult to tell it from V.32 bis) |
| B | Req10 | V.32 bis |
| C | Req08 | V.34 |
| D | ReqIF | V.34 half duplex (G3 fax) |
| E | ReqIF | V.90 issue 1 (asymmetric) |
| F | ReqIF | V.90 issue 2 (symmetric) |
| 10 to 7F | | Reserved (V.58) |
| 80 | ReqIF | X2 |
| 81 | ReqIF | K56flex |
| 82 | ReqIF | V.FC |
| 83 | ReqIF | V.32terbo |
| 84 | Req10 | Bell 212A, if the modem has it |
| 85 | Req10 | Bell 103, if the modem has it |
| 86 to FF | | Reserved for manufacturers |

The specification shows the reserved range as "E-7F". Codes E and F are
V.90, so the reserved V.58 range starts at 10.

## Table 7: the error control (key 40)

This table comes from errorControlActive (V.58 3.5.2).

| Code | Status | Protocol |
|---|---|---|
| 0 | Req08 | None |
| 1 | Req08 | V.42 LAPM |
| 2 | Req08 | The alternative protocol of V.42 (MNP) |
| 3 to 7F | | Reserved (V.58) |
| 80 | ReqIF | MNP 10 |
| 81 | ReqIF | ECP (Enhanced Cellular Protocol) |
| 82 | ReqIF | ETC (Enhanced Throughput Cellular) |
| 83 to FF | | Reserved for manufacturers |

## Table 8: the data compression (key 44)

This table comes from compressionActive (V.58 3.2.2).

| Code | Status | Compression |
|---|---|---|
| 0 | Req08 | None |
| 1 | Req08 | V.42 bis |
| 2 to 7F | | Reserved (V.58) |
| 80 | ReqIF | MNP 5 |
| 81 to FF | | Reserved for manufacturers |

## Table 9: the cause of the end of the call (key 60)

This table comes from callCleared (V.58-1994 3.6.4). The values are the
decimal values of V.58, in hexadecimal.

| Code | Status | Name | Group or note |
|---|---|---|---|
| 0 | Rec10 | CauseUnidentified | Call set-up |
| 1 | Req08 | No previous call | Not in V.58 |
| 2 | Req09 | The call is in progress | Not in V.58 |
| 3 | ReqIF | Call waiting signal | Not in V.58. Only if the modem can detect it |
| 4 | ReqIF | Delayed | The same as 2A |
| A | ReqIF | NMSinitiatedDialCall | Network management system |
| B | ReqIF | NMSinitiatedLeasedLineRestoral | |
| C | ReqIF | NMSinitiatedRedial | |
| D | ReqIF | NMSinitiatedDialDisconnect | |
| 14 | ReqIF | PowerLoss | DCE |
| 15 | ReqIF | EquipmentFailure | |
| 16 | ReqIF | FrontPanelDisconnectRequested | If the front panel has this control |
| 17 | ReqIF | FrontPanelLeasedLineRestoral | |
| 18 | ReqIF | AutomaticLeasedLineRestoral | |
| 19 | ReqIF | InactivityTimerExpired | |
| 1E | | cct116RestoralRequest | DTE interface |
| 1F | Req10 | cct108isOffInhibitsDial | |
| 20 | Req10 | cct108turnedOff | Hang-up with `&D2` |
| 28 | ReqIF | NoNumberProvided | Some national rules prohibit it |
| 29 | ReqIF | BlacklistedNumber | |
| 2A | ReqIF | CallAttemptsLimitExceeded | The same as "Delayed". Refer to ETS 300 001 |
| 2B | ReqIF | ExtensionPhoneOffHook | If the modem can detect an extension |
| 2C | Req08 | CallSetupFailTimerExpired | For example, the S7 timeout |
| 2D | ReqIF | IncomingCallDetected | A call came in during the dial command |
| 2E | ReqIF | LoopCurrentInterrupted | |
| 2F | Req08 | NoDialTone | |
| 30 | ReqIF | VoiceDetected | |
| 31 | ReqIF | ReorderTone | |
| 32 | ReqIF | SitTone | |
| 33 | ReqIF | EngagedTone | |
| 34 | ReqIF | LongSpaceDisconnect | If the modem is set to stop on a long space |
| 3C | Req08 | CarrierLost | Signal converter |
| 3D | Req10 | TrainingFailed | |
| 3E | Req10 | NoModulationinCommon | |
| 3F | Req08 | RetrainFailed | |
| 40 | Req10 | RetrainAttemptCountExceeded | |
| 41 | Req10 | GstnCleardownReceived | |
| 42 | Req10 | FaxDetected | If the call was not a fax call (refer to "Fax detection") |
| 46 | ReqIF | InTestMode | Test |
| 47 | ReqIF | IntrusiveSelfTestInitiated | |
| 50 | Req08 | AnyKeyAbort | Call control |
| 51 | Req08 | DteHangupCommand | `ATH` stopped the previous call |
| 52 | Req10 | DteResetCommand | `ATZ` stopped the previous call |
| 5A | Req10 | FrameReject | Error control |
| 5B | Req08 | NoErrorControlEstablished | Error control was mandatory |
| 5C | Req10 | ProtocolViolation | |
| 5D | Req08 | n400exceeded | |
| 5E | Req10 | NegotiationFailed | |
| 5F | Req10 | DisconnectFrameReceived | |
| 60 | Req10 | SabmeFrameReceived | |
| 64 | Req10 | LossOfSynchronization | Data compression |

### Fax detection

A calling data modem that receives ANS and then V.21 channel 2 with
flags must report fax detected. An answering data modem that goes off
hook and hears CNG must also report fax detected.

## Example (Appendix I)

This example shows a data call that completed, with some errors and a
retrain during the call.

| Line | Meaning |
|---|---|
| `DIAG <2A4D3263 0=10>` | Version 1.0 |
| `DIAG <2A4D3263 1=06 2=0 3=0>` | Data answer signal; data only; asynchronous |
| `DIAG <2A4D3263 5="C14513902A" 6="A145">` | The V.8 CM and JM |
| `DIAG <2A4D3263 10=1F 11=0C 12=52>` | Receive level -31 dBm; transmit level -12 dBm; noise level -82 dBm |
| `DIAG <2A4D3263 14=03 15=05 16=10>` | The echo losses and the echo delay |
| `DIAG <2A4D3263 20=C 22=780 24=0C80 26=79E0>` | Transmitter: V.34 |
| `DIAG <2A4D3263 21=D 25=1F40 27=DAC0>` | Receiver: PCM; initial receive rate 56000 bit/s |
| `DIAG <2A4D3263 30=00 31=03 32=01 33=01>` | No carrier loss; 3 rate renegotiations; 1 retrain requested and granted |
| `DIAG <2A4D3263 34=7080 35=CB20>` | Final rates: transmit 28800 bit/s, receive 52000 bit/s |
| `DIAG <2A4D3263 40=1 41=100>` | LAPM; frame size 256 |
| `DIAG <2A4D3263 42=0 43=0>` | No timeouts or NAKs |
| `DIAG <2A4D3263 44=1 45=400>` | V.42 bis; dictionary size 1024 |
| `DIAG <2A4D3263 50=2 51=2>` | Hardware flow control in the two directions |
| `DIAG <2A4D3263 52=343CC 54=0>` | 213964 characters from the DTE; none lost |
| `DIAG <2A4D3263 53=7230E6 55=47>` | 7483622 characters to the DTE; 71 lost |
| `DIAG <2A4D3263 56=29D 58=0001>` | 669 frames sent; 1 frame error |
| `DIAG <2A4D3263 58=2A4B 59=0004>` | 10827 frames received; 4 frame errors |
| `DIAG <2A4D3263 60=51>` | The local PC hung up |

The example in the specification has some errors:

- Key 1 has the value 06 (text telephone). The description is "data
  answer signal", which is code 7.
- The CM and JM are in keys 5 and 6. Table 1 gives keys 4 and 5.
- The descriptions of keys 14, 15 and 16 are not in the same order as
  the keys. Key 16 (10 hexadecimal) is 16 ms of far echo delay.
- Key 24 is 0C80 (3200), and key 22 is 780 (1920). The description
  swaps the carrier frequency and the symbol rate. Correct values for
  V.34 are a symbol rate of 3200 (C80) and a carrier of 1920 (780).
- Key 21 is D (V.34 half duplex fax). The description is "V.90". In
  Table 6, V.90 is E or F.
- Key 56 is 29D, which is 669. The description gives 597.
- The line for the received frames uses key 58. It must be key 57.

## Compliance (Appendix II)

### Minimum functionality

| Level | The modem must give |
|---|---|
| No call since power on or reset | Key 0 (version, for example 08, 09 or 10), and key 60 with the value 1 (no previous call) |
| 0.8, after a data call | Key 0 (08 or more), key 1, keys 10 to 12, keys 20 to 23, 26 and 27, keys 32 to 35, keys 40 and 44, key 60 |
| 0.9, after a data call | Also key 2 (values 0 and 1 at least), key 3, keys 41 to 43, keys 56 to 59 |
| 1.0, after a data call | Also keys 4 and 5, keys 13 to 18, keys 24 and 25, keys 30 and 31, key 45, keys 50 to 55 |

New modems should reach level 0.9 in 90 days after the publication of
version 0.9. They should reach level 1.0 in 6 months after the
publication of version 1.0.

### Tests

A test of compliance has two questions:

1. Does the modem give the mandatory data?
2. Is the data sufficiently accurate?

- Key 0: the modem gives the version. There is nothing to examine.
- Local items: keys 1, 2, 3 and 50 to 55. Compare key 1 with the call
  progress results (for example, `CONNECT`, `BUSY` or `NO DIALTONE`). To
  examine keys 54 and 55, make a slow connection, send characters
  faster than the line rate, and ignore circuit 106.
- Negotiation items: the two modems must agree on the multimedia mode,
  the modulation, the error control and the data compression. If they
  do not agree, the report is incorrect, or one modem is defective. The
  measured levels of the two modems can be different. A test must not
  compare them.
- Data transfer items: make a transfer with few impairments, and make a
  transfer with many impairments. The characters that one modem sends
  must be almost the same as the characters that the other modem
  receives. The transmitted frames can be more than the sum of the good
  and the bad received frames, because errors can hide frame
  boundaries. Key 58 depends on the reports of the far modem. To test
  code 3E (no modulation in common), use `+MS` of V.250 at the two
  modems.
- Call termination items: the test must include codes 1 and 2, 1F and
  20, 2C, 2F and 3C, 50 to 52, and 5B. Some causes, for example 5C
  and 60, need a special LAPM implementation.

## Commentary (Appendix III)

This appendix is informative.

- Line conditions: keys 10 to 18 show the line conditions. Key 18 is
  important on V.34, because it shows the line as the modems see it.
- Negotiation and training: the modems are most sensitive to the line
  in negotiation and training. If the two modems do not agree, the call
  fails.
- Operation: retrains and rate renegotiations are frequent on V.34.
  Keys 5A to 64 find LAPM errors that cause disconnections.
- The local port: at 115200 bit/s, the serial port can lose data. An
  unbuffered UART (16450) needs an interrupt response in less than
  100 microseconds for each character. Other drivers can hold the bus
  too long. Data is also lost if the DTE sends after CTS (circuit 106)
  goes off or after XOFF. Compare the count of the application (for
  example, Microsoft RAS) with key 53.
- Call termination: many users do not know that call waiting can stop a
  modem call. A person who lifts an extension telephone can also stop
  the call.

## UMUD in D-Modem

`AT#UD` is in `Modem::unimodem_diag()` (`core/modem.cpp`).

- Key 0 is always 10.
- With no call in the log, the modem gives key 1 = 0 and key 60 = 1. If
  `ATZ` stopped the last call, key 60 is 52.
- Key 1 is 7 or 8 for a data call (caller or answerer), and 9 or A for
  a fax call. It is 1 for no dial tone, 3 for busy, and 4 for other
  failures.
- Keys 4 and 5 give the V.8 CM and JM, if the call used V.8.
- Keys 13 to 18 and 22 to 25 are given only for modulations that
  measure them.
- Keys 20 and 21 use the V.58 code of the modulation, or the PCM code
  in the PCM direction.
- Key 40 is 82 (ETC) when ETC is on with error control.
- Key 44 uses the manufacturer codes 81 for V.44 and 82 for zstd. These
  codes are D-Modem extensions.
- Keys 50 and 51 come from `&H`.

For the command, refer to [The core: technical
details](../core-details.md).
