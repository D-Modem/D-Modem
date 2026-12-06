# T.32: technical details

This page gives the commands, the reports, the data streams and the
parameters of T.32 (08/95). For a summary, refer to [T.32](t32.md).

## The action commands (Table 5)

| Command | Function |
|---|---|
| `D` | Dial, then phase B. The modem gives the DIS reports and OK. |
| `A` | Answer, then phase B. The modem gives the DCS reports and OK. |
| `+FDT` | Send a page: CONNECT, then the page data from the DTE |
| `+FDR` | Receive a page: CONNECT, then the page data to the DTE |
| `+FKS` | End the session in order (DCN) |
| `+FIP[=0]` | Set all the Class 2 parameters to their start values. `+FCLASS` does not change. |

## The reports (Table 6)

| Report | Meaning | Enabled by |
|---|---|---|
| `+FCO` | Connection to a fax machine | Always |
| `+FHS:<hsc>` | The call ended, with the status `hsc` (Table 20) | Always |
| `+FIS:`, `+FTC:` | The DIS or DTC capabilities of the remote | `+FNR` rpr |
| `+FCS:` | The DCS: the session parameters | `+FNR` tpr |
| `+FTI:`, `+FCI:`, `+FPI:` | The TSI, CSI or CIG identity of the remote | `+FNR` idr |
| `+FNF:`, `+FNS:`, `+FNC:` | The NSF, NSS or NSC frames | `+FNR` nsr |
| `+FPO` | The remote has a document to poll | Always |
| `+FPS:` | The status of a received page | Always |
| `+FET:` | The post-page message of a received page | Always |

## The data streams (Table 9)

| Pair | Direction | Meaning |
|---|---|---|
| `<DLE><DLE>` | Both | One `<DLE>` |
| `<DLE><SUB>` | Both | Two `<DLE>` |
| `<DLE><,>` | DTE to modem | End of page. More pages follow (MPS). |
| `<DLE><;>` | DTE to modem | End of document (EOM) |
| `<DLE><.>` | DTE to modem | End of the last page (EOP) |
| `<DLE><ETX>` | Modem to DTE | End of a received page |
| `<DC2>` | DTE to modem | The DTE is ready for the page data |

After `<DLE><ppm>`, the modem sends the post-page message. It gives OK
or ERROR when the remote answers. After EOP, it sends DCN, then gives
`+FHS:00` and OK (Appendix II.1).

## The parameters (Tables 7 and 8, Appendix I)

| Parameter | Start value | Range | Function |
|---|---|---|---|
| `+FCC`, `+FIS` | Manufacturer | Table 21 | The capabilities, and the values for the next session |
| `+FCS` | — | Read only | The current session |
| `+FLI`, `+FPI` | Empty | 20 characters | The local identity (TSI or CSI, CIG) |
| `+FLP`, `+FSP` | 0 | 0, 1 | A document to poll, polling enabled |
| `+FCR` | Manufacturer | 0, 1 | Can receive |
| `+FNR` | 0,0,0,0 | 0, 1 each | Report enables: rpr, tpr, idr, nsr |
| `+FIE` | 0 | 0, 1 | Accept the procedure interrupts of the remote |
| `+FPS` | 1 | 1–5 | The page status for the next page received |
| `+FCQ` | 1,0 | 0–2, 0–2 | Copy quality checking |
| `+FCT` | 1Eh | 0–FFh | Phase C timeout (s) |
| `+FRY` | 0 | 0–FFh | CTC retries |
| `+FMS` | 0 | 0–5 | Minimum phase C rate |
| `+FIT` | 0,0 | 0–255, 0–1 | DTE inactivity timer |
| `+FPP` | 0 | 0, 1 | Packet protocol |
| `+FBO` | 0 | 0–3 | Bit order of the page data |
| `+FEA` | 0 | 0, 1 | EOL alignment of received data |
| `+FSA`, `+FPA`, `+FPW` | Empty | 20 characters | The subaddress (SUB), the selective polling address (SEP) and the password (SID, PWD) to send |
| `+FAP` | 0,0,0 | 0, 1 each | Accept and report SUB, SEP and PWD |
| `+FNS` | Empty | 90 octets | The FIF of the NSF, NSC or NSS to send, in hexadecimal. Each command adds to it. `""` empties it. |
| `+FFC` | 0,0,0,0 | 0–3, 0–2, 0–3, 0–2 | Check or convert the page data format codes (Table 28) |
| `+FBU`, `+FND`, `+FRQ` | 0 | See Appendix I | Other optional services |

## T.32 in D-Modem

| Item | D-Modem (`dsp/fax_class2.cpp`, `core/at.cpp`) |
|---|---|
| Classes | `+FCLASS=2.0`, and `+FCLASS=2` with the Class 2 names (`+FCON`, `+FDIS`, `+FPTS`, `+FHNG` and others) |
| Page data | MH with EOLs, in the bit order of `+FBO`. The engine codes the pages again for the line (MR, ECM). |
| Page widths | A4, B4 and A3 (wd 0 to 2 of `+FCC`). The DIS offers the `+FIS` width. `+FIS:` gives the remote's widest page, and `+FCS:` the session's width. |
| Page lengths | The DIS offers the `+FIS` length (ln 0 A4, 1 B4, 2 unlimited, DIS bits 19 and 20). `+FIS:` gives the remote's longest page, and `+FCS:` the session's length. |
| Format codes | With `+FFC`, the modem reads `<DLE>a` to `<DLE>n` in the `+FDT` data. It checks them (`+FHS:41`, `45`, `47`) or converts the page: the resolution, the width (centred or smaller) and MR or MMR data. lnc 1 checks the length code (`<DLE>c` to `<DLE>e`): a length that is longer than the session's gives `+FHS:46`. lnc 2 and 3 divide a page that is longer than the session's length (297 or 364 mm, T.4 2.2) into partial pages (§7.6). MPS goes between the partial pages, and the DTE sees one page. |
| End of page | `<DLE><ppm>` in Class 2.0. Also `<DLE><ETX>` and then `+FET=<n>`, as in Class 2. |
| Reports | Class 2.0: as `+FNR` enables. Class 2: all. |
| `+FIP` | All the Class 2 parameters to their start values |
| Parameters | All the parameters of Appendix I. Values out of range give ERROR. Class 2.0 gives and takes them in hexadecimal. |
| Effects | `+FCC`, `+FIS`, `+FLI`, `+FPI`, `+FSA`, `+FPA`, `+FPW`, `+FAP`, `+FLP`, `+FSP`, `+FBO`, `+FNR` and `+FIT` have an effect. The others are kept. |
| Polling | `+FLP` and `+FSP`. Selective polling with `+FPA` and `+FAP`. |
| Addresses | The modem sends SUB, SEP and SID or PWD only if the remote accepts them. With `+FAP`, it reports `+FPW:`, `+FSA:` and `+FPA:` before `+FTI:` or `+FPI:` (Table 12). Class 2.0 only. |
| V.34 and T.38 | V.34 half-duplex for a `+FIS` rate above 5 with ECM. T.38 at all points of the call. |
| Non-standard frames | `+FNS` goes in the NSF with the DIS, the NSC with the DTC and the NSS with the DCS. With nsr of `+FNR`, the modem reports `+FNF:`, `+FNC:` and `+FNS:` first (Tables 12 and 13). Class 2.0 only. |
| Procedure interrupts | `<DLE><pri>` in the `+FDT` data asks for one. A receiver with `+FIE=1` reports `+FET:3` to `5` and sets `+FPS` to 5. Its next `+FDR` sends PIP or PIN for a `+FPS` of 5 or 4, else MCF. Both modems then give `+FVO` and OK (ERROR after PIN). `ATA` or `ATD` starts phase B again. A DCN after our PIP or PIN gives `+FHS:A3`. With `+FIE=1`, the receiver sends its response to each post-page command after the DTE's next `+FDR` (T3 at most). Thus a `+FPS` of 4 or 5 before that `+FDR` asks for an interrupt for the page that came (§8.3.4.8). |
| Packet protocol | With `+FPP=1` (Class 2 and 2.0), the result codes and the received page go to the DTE in packets (clause 9): the length octet, the DTE's `<ACK>`, the body (254 octets at most) and `<ETB>`, then the DTE's `<ACK>` or `<NAK>` (the body again). A body of 254 octets ends with `<SOH>` when the next packet waits with the same length: after the DTE's `<ACK>`, the next body follows with no length octet (§9.2). After the DTE's `<ENQ>` (§9.8), the modem ends the body at once (the octets that the DTE did not get yet are not sent), and sends it again after the `<NAK>`. After 3 s with no answer, the modem sends the length octet, `<ETB>` or `<SOH>` again. A single `<DC1>`, `<DC3>` or `<CAN>` goes as it is. No packet has a length of 11h, 13h or 18h. The page's `<SOH>` and `<ETB>` octets go as `<DLE>A` and `<DLE>W`. The modem does not echo the command lines. A change of `+FCLASS` sets `+FPP` to 0. |

The tests `Classes/CoreFax2.*`, `Core.Fax2Abort`, `Core.Fax2Poll`,
`Core.Fax2PollV34`, `Core.Fax2SelectivePollAndSubaddress`,
`Core.Fax2NonStandardFrames`, `Core.Fax2WidthsAndFormatConversion`,
`Core.Fax2ProcedureInterrupt` and `Core.Fax2PacketProtocol`
(`core/test/core_test.cpp`) send fax calls between
two D-Modem modems in Class 2 and Class 2.0.

## Corrections (2026-11)

| Error | Correction |
|---|---|
| Class 2.0 did not accept `<DLE><ppm>` at the end of the page data. The page did not end. | `<DLE><,>`, `<DLE><;>` and `<DLE><.>` end the page with MPS, EOM or EOP (§8.3.3.7). |
| Class 2.0 gave all the reports. `+FNR` had no effect. | `+FNR` enables the reports. All are off at the start (§8.5.1.11). |
| `+FIP` gave OK, but it changed no parameter | `+FIP` sets the Class 2 parameters to their start values (§8.3.6) |
| `+FCQ?`, `+FCT?` and other parameters gave 0, not their start values. `=?` gave no range. | They give the values of Appendix I and their ranges. Values out of range give ERROR. |

The tests `Core.Fax2PostPageDle`, `Core.Fax2ReportsAsFnr` and
`Core.Fax2Parameters` (`core/test/core_test.cpp`) check these
corrections.
