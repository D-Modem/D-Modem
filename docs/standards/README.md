# The standards in Simplified Technical English

This folder has a description of each ITU-T (formerly CCITT)
Recommendation that D-Modem implements, and of the other standards
that D-Modem must obey (ETSI and others). Each page tells what the
standard does and how it operates, in ASD-STE100 Simplified Technical
English.

The pages are our own descriptions. They are not copies or translations of
the Recommendations, because ITU-T does not let persons share copies. For
the normative text, download the Recommendations with
`docs/specs/fetch.sh`. For the location of each standard in the code,
refer to [ITU-T Recommendations](../specs/README.md).

Each standard has two pages. The first page is a summary: what the standard
does, the main steps and where D-Modem uses it. The second page,
"technical details", gives the signals, the timing, the codes and the
implementation in D-Modem.

A standard that has no link has no pages yet.

Each page has a "Related standards" section. In that section, the name of
a standard links to our page for that standard. The "ITU-T" link after
the name goes to the page of the Recommendation on the ITU-T website. If
we have no page for a standard, the name has no link, and only the
"ITU-T" link is given.

## Start-up and call control

| Recommendation | Subject |
|---|---|
| [V.8](v8.md) ([details](v8-details.md)) | The start of a data call: ANSam, CM, JM and CJ |
| [V.8 bis](v8bis.md) ([details](v8bis-details.md)) | Identification and selection of a mode before V.8 |
| [V.25](v25.md) ([details](v25-details.md)) | Answer tones, call tones and echo canceller disabling |
| [V.13](v13.md) ([details](v13-details.md)) | Simulated carrier control |

## Modulations for the telephone line

| Recommendation | Subject |
|---|---|
| [V.21](v21.md) ([details](v21-details.md)) | 300 bit/s FSK, duplex |
| [V.22](v22.md) ([details](v22-details.md)) | 1200 bit/s DPSK, duplex |
| [V.22 bis](v22bis.md) ([details](v22bis-details.md)) | 2400 bit/s QAM, duplex |
| [V.23](v23.md) ([details](v23-details.md)) | 1200/75 bit/s FSK |
| [V.26 bis](v26bis.md) ([details](v26bis-details.md)) | 2400/1200 bit/s, with a 75 bit/s backward channel |
| [V.26 ter](v26ter.md) ([details](v26ter-details.md)) | 2400 bit/s duplex, with echo cancellation |
| [V.27 ter](v27ter.md) ([details](v27ter-details.md)) | 4800/2400 bit/s |
| [V.29](v29.md) ([details](v29-details.md)) | 9600 bit/s |
| [V.32](v32.md) ([details](v32-details.md)) | 9600 bit/s duplex, with trellis coding |
| [V.32 bis](v32bis.md) ([details](v32bis-details.md)) | 14400 bit/s duplex |
| [V.33](v33.md) ([details](v33-details.md)) | 14400 bit/s on 4-wire leased circuits |
| [V.17](v17.md) ([details](v17-details.md)) | 14400 bit/s for fax |
| [V.34](v34.md) ([details](v34-details.md)) | 33600 bit/s duplex |
| [V.90](v90.md) ([details](v90-details.md)) | 56000 bit/s downstream, with a digital modem and an analogue modem |
| [V.91](v91.md) ([details](v91-details.md)) | PCM between two digital modems |
| [V.92](v92.md) ([details](v92-details.md)) | Quick connect, modem-on-hold and PCM upstream |
| [V.18](v18.md) ([details](v18-details.md)) | Text telephones |
| [V.61](v61.md) ([details](v61-details.md)) | Analogue simultaneous voice and data |

## Error correction and data compression

| Recommendation | Subject |
|---|---|
| [V.42](v42.md) ([details](v42-details.md)) | Error correction (LAPM) |
| [V.42 bis](v42bis.md) ([details](v42bis-details.md)) | Data compression |
| [V.44](v44.md) ([details](v44-details.md)) | Data compression (LZJH) |
| [X.75](x75.md) ([details](x75-details.md)) | LAPB on an ISDN data call |

## Voice and data together

| Recommendation | Subject |
|---|---|
| [V.70](v70.md) ([details](v70-details.md)) | Digital simultaneous voice and data (DSVD) |
| [V.75](v75.md) ([details](v75-details.md)) | The control of DSVD |
| [V.76](v76.md) ([details](v76-details.md)) | A multiplexer on LAPM |
| [H.245](h245.md) ([details](h245-details.md)) | Control messages for multimedia |
| [G.729](g729.md) ([details](g729-details.md)) | Speech coding at 8 kbit/s, with Annexes A and B |
| [G.711](g711.md) ([details](g711-details.md)) | PCM of voice frequencies (µ-law and A-law) |

## ISDN and IP networks

| Recommendation | Subject |
|---|---|
| [V.110](v110.md) ([details](v110-details.md)) | Rate adaption on an ISDN B-channel |
| [V.120](v120.md) ([details](v120-details.md)) | HDLC rate adaption on an ISDN B-channel |
| [V.150.1](v150-1.md) ([details](v150-1-details.md)) | Modem relay over IP |
| [V.152](v152.md) ([details](v152-details.md)) | Voice band data over IP |

## The interface to the computer

| Recommendation | Subject |
|---|---|
| [V.250](v250.md) ([details](v250-details.md)) | AT commands |
| [V.251](v251.md) ([details](v251-details.md)) | AT commands for V.8 and V.8 bis |
| [V.253](v253.md) ([details](v253-details.md)) | AT commands for voice |
| [V.80](v80.md) ([details](v80-details.md)) | Synchronous access mode |

## Tests and management

| Recommendation | Subject |
|---|---|
| [V.54](v54.md) ([details](v54-details.md)) | Loop test devices |
| [V.52 and O.153](v52.md) ([details](v52-details.md)) | The 511-bit test pattern |
| [V.58](v58.md) ([details](v58-details.md)) | The management information model of a DCE |
| [V.59](v59.md) ([details](v59-details.md)) | Managed objects for diagnostic information |

## Fax

| Recommendation | Subject |
|---|---|
| [T.30](t30.md) ([details](t30-details.md)) | The procedures of a Group 3 fax call |
| [T.4](t4.md) ([details](t4-details.md)) | Group 3 fax pages: MH and MR coding |
| [T.6](t6.md) ([details](t6-details.md)) | MMR coding |
| [T.31](t31.md) ([details](t31-details.md)) | Class 1 fax AT commands |
| [T.32](t32.md) ([details](t32-details.md)) | Class 2 and Class 2.0 fax AT commands |
| [T.38](t38.md) ([details](t38-details.md)) | Fax over IP |
| [T.82](t82.md) ([details](t82-details.md)) | JBIG coding of bi-level images |
| [T.85](t85.md) ([details](t85-details.md)) | JBIG for fax pages |
| [T.42](t42.md) ([details](t42-details.md)) | Colour fax with JPEG |
| [T.43](t43.md) ([details](t43-details.md)) | Lossless colour and grey-scale fax |
| [T.44](t44.md) ([details](t44-details.md)) | Mixed raster content |
| [T.45](t45.md) ([details](t45-details.md)) | Run-length colour encoding |
| [T.88](t88.md) ([details](t88-details.md)) | JBIG2 bi-level image coding, and its fax profiles (T.89) |
| [T.434](t434.md) ([details](t434-details.md)) | Binary file transfer |

## ETSI: terminals on the analogue PSTN

ETSI publishes its standards free of charge. Each page gives the link
to the PDF on etsi.org. The details page of each standard has a table
of the compliance of D-Modem with each rule.

| Standard | Subject |
|---|---|
| [TBR 21](tbr21.md) ([details](tbr21-details.md)) | Attachment of terminals (not voice telephones) to the analogue PSTN in Europe (CTR 21) |
| [ES 203 021](es203021.md) ([details](es203021-details.md)) | The update of TBR 21: harmonized attachment requirements, parts 1 to 3 |
| [ETS 300 001](ets300001.md) ([details](ets300001-details.md)) | The national requirements of each European country before TBR 21 |
| [ETS 300 114](ets300114.md) ([details](ets300114-details.md)) | Basic requirements and tests for PSTN modems, with the test lines of Annex C |
| [ES 201 970](es201970.md) ([details](es201970-details.md)) | The network side of the 2-wire analogue interface |
| [ES 201 187](es201187.md) ([details](es201187-details.md)) | Loop disconnect (pulse) dialling |
| [ES 201 235](es201235.md) ([details](es201235-details.md)) | DTMF transmitters and receivers, parts 1 to 4 |

## ETSI: caller ID and short messages

| Standard | Subject |
|---|---|
| [EN 300 659](en300659.md) ([details](en300659-details.md)) | Caller ID and display services: the network side, parts 1 to 3, with DTMF caller ID in Annex B |
| [ES 200 778](es200778.md) ([details](es200778-details.md)) | Caller ID and display services: the terminal side, parts 1 to 3 |
| [ES 201 912](es201912.md) ([details](es201912-details.md)) | Short messages (SMS) on the fixed network |

## ISDN

| Standard | Subject |
|---|---|
| [EN 300 403-1](en300403.md) ([details](en300403-details.md)) | Call control on the D-channel (Q.931 for Europe) |
| [EN 300 402](en300402.md) ([details](en300402-details.md)) | The data link layer of the D-channel (LAPD, Q.921 for Europe) |
| [Q.850](q850.md) ([details](q850-details.md)) | Cause values |
| [ETS 300 838](ets300838.md) ([details](ets300838-details.md)) | CAPI 2.0, the programming interface to ISDN |
| [I.460](i460.md) ([details](i460-details.md)) | Rate adaption to 64 kbit/s |

## ITU-T: the network and the DTE interface

| Recommendation | Subject |
|---|---|
| [E.180](e180.md) ([details](e180-details.md)) | The tones of the network: dial, ringing, busy, congestion |
| [Q.23 and Q.24](q24.md) ([details](q24-details.md)) | DTMF signals and their reception |
| [G.168](g168.md) ([details](g168-details.md)) | Echo cancellers of the network (with G.164 and G.165), and how a modem disables them |
| [V.56 bis](v56bis.md) ([details](v56bis-details.md)) | The network model to test modems |
| [K.21](k21.md) ([details](k21-details.md)) | Overvoltages and overcurrents on the line |
| [V.24 and V.28](v24.md) ([details](v24-details.md)) | The circuits between the DTE and the modem, and their levels |
| [V.14](v14.md) ([details](v14-details.md)) | Start-stop characters on a synchronous channel |
| [V.43](v43.md) ([details](v43-details.md)) | Data flow control |

## National rules outside Europe

| Rules | Subject |
|---|---|
| [FCC Part 68 and TIA-968](part68.md) ([details](part68-details.md)) | Terminal equipment on the US network |
| [CS-03](cs03.md) ([details](cs03-details.md)) | Terminal equipment on the Canadian network |
| [AS/CA S002](s002.md) ([details](s002-details.md)) | Customer equipment on the Australian analogue network |
| [PTC 200](ptc200.md) ([details](ptc200-details.md)) | Customer equipment on the New Zealand analogue network (Telepermit) |
| [Japan](japan.md) ([details](japan-details.md)) | The Japanese technical conditions for terminal equipment |

## IETF: SIP and RTP

| RFC | Subject |
|---|---|
| [RFC 3261](rfc3261.md) ([details](rfc3261-details.md)) | SIP, with RFC 3263 (finding the server) and RFC 3323 (privacy) |
| [RFC 3264](rfc3264.md) ([details](rfc3264-details.md)) | The SDP offer and answer, with RFC 8866 (SDP) |
| [RFC 3550](rfc3550.md) ([details](rfc3550-details.md)) | RTP and RTCP, with RFC 3551 (the audio profile) |
| [RFC 4733](rfc4733.md) ([details](rfc4733-details.md)) | Telephone events in RTP, with RFC 4734 (modem and fax tones) |
| [RFC 4040](rfc4040.md) ([details](rfc4040-details.md)) | CLEARMODE: a 64 kbit/s clear channel in RTP |
| [RFC 2198](rfc2198.md) ([details](rfc2198-details.md)) | Redundant audio in RTP, and RFC 5109 (FEC) |
| [RFC 3711](rfc3711.md) ([details](rfc3711-details.md)) | SRTP, with RFC 4568 (the keys in SDP) |

## Related standards

The pages above refer to these standards. D-Modem does not implement
them as a whole, or they are only a part of a different standard. They
have no pages yet. Each link goes to the page of the Recommendation on
the ITU-T website.

| Recommendation | Subject | Referred to by |
|---|---|---|
| [V.2](https://www.itu.int/rec/T-REC-V.2) | The power levels for data transmission on telephone lines | V.21, V.25, V.26 bis, V.26 ter, V.27 ter, V.29, V.32, V.33, V.61 |
| [V.25 bis](https://www.itu.int/rec/T-REC-V.25bis) | Dialling with a synchronous or asynchronous DTE | V.25 |
| [V.26](https://www.itu.int/rec/T-REC-V.26) | 2400 bit/s on 4-wire leased circuits | V.26 bis, V.27 ter, V.29 |
| [V.27](https://www.itu.int/rec/T-REC-V.27) | 4800 bit/s on leased circuits | V.27 ter, V.29 |
| [G.191](https://www.itu.int/rec/T-REC-G.191) | Software tools for speech and audio coding | G.711 |
| [G.721](https://www.itu.int/rec/T-REC-G.721), [G.726](https://www.itu.int/rec/T-REC-G.726) | ADPCM speech coding | G.711, V.253 |
| [H.223](https://www.itu.int/rec/T-REC-H.223), [H.324](https://www.itu.int/rec/T-REC-H.324) | Multimedia terminals on the telephone line | V.8, V.8 bis, V.80, V.251, H.245 |
| [H.248](https://www.itu.int/rec/T-REC-H.248), [H.323](https://www.itu.int/rec/T-REC-H.323) | Media gateway control and multimedia over IP | V.152, H.245 |
| [M.1020](https://www.itu.int/rec/T-REC-M.1020), [M.1025](https://www.itu.int/rec/T-REC-M.1025) | The quality of leased circuits | V.26 ter, V.29 |
| [M.3100](https://www.itu.int/rec/T-REC-M.3100), [X.722](https://www.itu.int/rec/T-REC-X.722) | The generic network information model, and GDMO | V.58 |
| [Q.922](https://www.itu.int/rec/T-REC-Q.922) | The frame relay data link (Q.921 is on the [EN 300 402](en300402.md) page) | V.120 |
| [T.35](https://www.itu.int/rec/T-REC-T.35) | Country codes and manufacturer codes | V.8 |
| [T.66](https://www.itu.int/rec/T-REC-T.66), [T.101](https://www.itu.int/rec/T-REC-T.101) | Codes for the V.8 call functions: Videotex and others | V.8, V.8 bis |
| [T.90](https://www.itu.int/rec/T-REC-T.90) | ISDN terminals for telematic services | X.75 |
| [X.30](https://www.itu.int/rec/T-REC-X.30) | ISDN support of X.21 terminals | V.110 |
| [X.25](https://www.itu.int/rec/T-REC-X.25) | Packet mode DTEs | X.75 |
| [X.691](https://www.itu.int/rec/T-REC-X.691) | The packed encoding rules (PER) of ASN.1 | H.245, V.75 |
