# T.30: technical details

This page gives the phases, the signals, the frames, the DIS bits that
D-Modem uses, the timers and the error correction mode of T.30
(09/2005). For a summary, refer to [T.30](t30.md).

## The phases of a call – §2, §5

| Phase | Content |
|---|---|
| A | The call set-up. The caller sends CNG. The answerer sends CED. |
| B | The pre-message procedure: identification (NSF, CSI, DIS; TSI, DCS), the training (TCF) and the answer to it (CFR or FTT) |
| C | The message: the pages (T.4), or the ECM blocks |
| D | The post-message procedure: MPS, EOM or EOP, and the answer (MCF, RTP, RTN, PIP or PIN). With ECM: PPS and EOR, and the answer (MCF, PPR, RNR, ERR) |
| E | The release of the call: DCN |

## The tones of phase A – §4

| Signal | Value |
|---|---|
| CNG | 1100 Hz, 0.5 s on, 3 s off |
| CED | 2100 Hz for 2.6 s to 4.0 s. The answerer waits 1.8 s to 2.5 s (at least 0.2 s) after the connection, before CED. After CED, 75 ms ± 20 ms of silence. |

## The control messages – §5.3

- A message is one or more HDLC frames on V.21 channel 2 (300 bit/s).
- Each frame has the address 0xFF, the control field 0x03 (0x13 on the
  last frame of the message), the FCF, the FIF and a 16-bit FCS.
- The preamble is flags for 1 s ± 15 % before the first frame.
- The gap between a received message and the answer is 75 ms ± 20 ms.
- A frame that is longer than 3.45 s (± 15 %) is not valid.
- The bits go LSB first. In the FIF, bit 1 of T.30 is the first bit
  on the line (the LSB of the first octet).

## The training check, TCF – §5.3.6

- TCF is zeros for 1.5 s ± 10 % on the modulation and the rate that
  the DCS selects.
- The receiver decides if the zeros are good enough. If yes, it sends
  CFR. If no, it sends FTT, and the sender selects a lower rate.

## The DIS, DTC and DCS bits that D-Modem uses (Table 2)

| Bits | Meaning |
|---|---|
| 6 | V.8 capabilities (V.34 fax) |
| 9 | A document to poll (DIS) |
| 10 | Receives (DIS); receive mode (DCS) |
| 11–14 | The modulation and the rate: V.27 ter, V.29, V.17 |
| 15 | Fine resolution (7.7 lines/mm) |
| 16 | MR coding |
| 17, 18 | The recording width. 0 0 is A4 (1728 pels). With `wide` 1, the DIS gives 0 1 (A4, B4 and A3). With `wide` 2, it gives 1 0 (A4 and B4). The DCS gives the width of the page. |
| 19, 20 | The recording length. 0 0 is A4, 1 0 is A4 and B4, 0 1 is unlimited. |
| 21–23 | The minimum scan line time. 1 1 1 is 0 ms. |
| 24 | Extend: a fourth octet follows (and each eighth bit after it) |
| 26 | The uncompressed mode. The DIS sets it. The DCS sets it when MR or MMR rows can be uncompressed. |
| 27 | ECM |
| 28 | The ECM frame size: 0 is 256 octets, 1 is 64 octets |
| 36, 37 | T.43 and plane interleave |
| 47 | Selective polling (SEP). The DIS sets it if `take_sep` is set. |
| 49 | Subaddressing (SUB). The DIS sets it if `take_sub` is set. |
| 50 | Password (SID, PWD). The DIS sets it if `take_pwd` is set. |
| 53 | Binary file transfer (T.434) |
| 68, 69, 73 | JPEG (T.42), full colour, no subsampling |
| 71 | JPEG and T.43 with 12 bits a component. The DCS sets it (and not bit 70) if `jpeg_bits` is 12. |
| 74, 75 | JPEG with other illuminants and other gamuts (the decoder reads G3FAX1 and G3FAX2) |
| 78, 79 | T.85 and the L0 option |
| 80, 88, 92–95 | T.44 (MRC). Bits 92 to 94 are the mode, bit 94 is the MSB (Note 50). The DIS offers mode 4 (or `mrc_max`). |
| 113, 114 | Double-sided pages: the alternate mode (113) and the continuous mode (114, Note 68: with 113). The DIS offers them with `duplex` (1: 113, 2: both). The DCS sets the mode of the sender's `duplex` if the DIS has it. |
| 115 | MRCbw (T.4 H.5.5): black and white pages in T.44. The DIS sets it with the T.44 mode bits, also with `no_colour`. A DCS with the T.44 mode bits and without bit 68 selects MRCbw. The DCS does not set bit 115. |
| 116 | T.45 (run-length colour), with T.44 mode 4 |
| 117, 118 | The SharedDataMemory level. The DIS offers level 1 (0, 1: 1 Mbyte). The DCS of mode 4 sets level 1. |
| 119 | T.44 with the image layers in YCC (T.44 Table 2 bits 3 to 5). The DIS sets it when it offers T.44. The DCS sets it if `mrc_ycc` is set and the DIS has it. |
| 124–126 | The T.89 profiles of JBIG2 (bit 126 is the LSB). The DIS offers profiles 2 and 3 (1, 0, 0). The DCS of mode 4 sets profile 2 (0, 1, 0). |
| 127 | sYCC JPEG (Annex K, T.4 Annex I). The DCS sets it (and not bits 68 to 75) if `jpeg_ycc` is set. |

## The timers (5.4.3, Annex A)

| Timer | Value | Use |
|---|---|---|
| T1 | 35 s ± 5 s | The time to find the other fax machine |
| T2 | 6 s ± 1 s | The time to wait for a command |
| T3 | 10 s ± 5 s | The time to alert the operator |
| T4 | 3 s ± 15 % | The time to wait for a response |
| T5 | 60 s ± 5 s | ECM: the time from the first RNR. If the receiver is still busy at the end of T5, the sender disconnects. |

A command without a response is sent again. After three tries, the
machine disconnects (§5.4.2).

## The error correction mode (Annex A)

- The page goes in blocks of up to 256 frames. Each frame (FCD) has a
  frame number and 64 or 256 octets of page data.
- RCP frames end the block on the fast modulation.
- Then the sender sends PPS on V.21 with the page and block counts and
  the number of frames.
- The receiver sends MCF if all frames are good. Else it sends PPR
  with a map of the frames to send again.
- After four PPRs for the same block, the sender sends CTC (continue
  to correct, perhaps at a lower rate) or EOR (end of retransmission).
- RNR tells the sender that the receiver is busy. The sender sends RR
  until the receiver sends MCF or PPR, or until T5 ends.

## T.30 in D-Modem

| Item | D-Modem (`dsp/t30.cpp`) |
|---|---|
| Roles | Sender and receiver, caller and answerer, polling (DTC) |
| Tones | CNG 0.5 s on, 3 s off. CED after 200 ms of silence, for 3 s, then 75 ms of silence. |
| Preamble | 296 bits of flags (0.99 s) before a message on V.21 |
| Frame codes | All the FCFs agree with T.30 (checked code by code) |
| TCF | 1.5 s of zeros. The receiver sends CFR for a run of zeros of 0.75 s or more. |
| Modulations | V.27 ter, V.29 and V.17. V.34 half-duplex with V.8. |
| Coding | MH and MR; with ECM, also MMR, T.85, T.42, T.43, T.44 and T.434 |
| Recording length | The DIS offers an unlimited length, or A4 or B4 (`rec_length`). The DCS selects the longest length in the DIS. `t30_status` gives the length of the session and the longest length of the remote. |
| Timers | T1 35 s, T2 6 s, T3 8 s, T4 3 s, T5 60 s. Three tries for a command. |
| ECM | 256-frame blocks, 64 or 256 octets, PPR, CTC after four PPRs, RNR and RR |
| T.38 | The same procedure on IFP packets |
| Addresses | SUB and SID with the DCS, SEP and PWD with the DTC. The machine sends them only if the DIS bits 49, 47 and 50 are set. It sets those bits for the frames that it accepts. |
| Non-standard frames | NSF with the DIS, NSC with the DTC, NSS with the DCS, if the host gives a FIF (90 octets at most). The machine keeps the last received NSF, NSS and NSC for the host. |
| Long messages | A message that is still on the line when T2 or T4 ends gets its time: the preamble and 3.45 s (3 s + 15 %) of frames (§5.3.1). |
| Procedure interrupts | The host asks for one: the sender sends PRI-MPS, PRI-EOM or PRI-EOP, and the receiver sends PIP or PIN. With `interrupts`, the machine accepts the remote's request. A receiver waits for its host for T3 after a PRI-Q, then sends MCF or RTN. A sender that receives PIP or PIN for its own request sends PRI-Q. When both agree, the machines stop, and the host starts phase B again (`t30_restart()`). With ECM (A.6), the request is the PPS of the last block of the page (PPS-PRI-MPS, PPS-PRI-EOM or PPS-PRI-EOP), never a partial page. The receiver sends PIP or PIN when all the frames of the block are correct, else PPR. A sender that receives PIP or PIN for its own request sends the PPS again as PPS-PRI-Q. A receiver whose host asks for an interrupt sends PIN for an EOR at the end of a page. With `hold_post`, a receiver waits for its host (T3 at most) after each post-page command of a good page, so that the host can ask for an interrupt (PIP, or PIN with `t30_interrupt(t, 1)`) for that page. |
| Double-sided pages | Notes 66 and 67. With `duplex`, a sender gives its pages in the sequence of the mode (1: front, back, front, ...; 2: all the fronts, then all the backs). `t30_status` gives the mode of the call (`duplex`: 0, 1 or 2) to the two hosts. The receiver's host can print the pages on two sides, or on one side (Note 66). |
| MRCbw | With `mrcbw`, the sender sends black and white pages in T.44 when the DIS has bit 115. The page has only the mask (layer 2). Mode 4 does not need T.45. A standard page goes at 200 by 200 pels an inch: each row goes two times. The receiver does not use the image layers, and makes a black and white page. |
| T.44 mode | The sender uses the highest mode that the DIS and `mrc_max` permit. It uses mode 4 only if the DIS also has bit 116, a SharedDataMemory level and T.89 profile 2. Else it uses mode 3 at most. With `mrc_ycc`, it sends the image layers in YCC if the DIS has bit 119 (not for MRCbw). The receiver reads CIELAB and YCC layers, in all gamuts and illuminants (bits 74 and 75). |
| T.44 JBIG2 masks | `mrc_jbig2` sets the JBIG2 coding of the mode 4 masks. It is a set of bits: `T30_JBIG2_MATCH` (1, symbol matching, lossy), `T30_JBIG2_REFINE` (2, symbol matching and refinement, lossless) and `T30_JBIG2_HALFTONE` (4, halftone regions). The default is 0, lossless symbol coding. The DCS gives T.89 profile 2. Refinement is not in T.89 profiles 1 to 3. Thus, use `T30_JBIG2_REFINE` only for a receiver that decodes all of T.88, for example D-Modem. |
| T.44 shared data | The receiver keeps the global shared data of mode 4 (T.44 B.4, scope 0) from one page to the next page. It forgets this data at the end of the document (EOP or EOM). |

The tests `T30*` (`dsp/test/fax_test.cpp` and
`dsp/test/t30_v34_test.cpp`) send fax calls between two D-Modem fax
machines, with the different modes and options. The tests `T30Spandsp`
(`dsp/test/t30_spandsp.cpp`) send fax calls between D-Modem and
spandsp. The tests in `dsp/test/t38_test.cpp` send fax calls on T.38.

## Corrections (2026-11)

| Error | Correction |
|---|---|
| The DIS and the DCS set bit 19 only (A4 and B4). D-Modem sends any length of page. | The DIS sets bit 20 only (unlimited length). The DCS selects bit 20, else bit 19, else A4, from the bits of the DIS. |
| The sender counted RNR messages (60) to end a busy receiver. With the gaps and the T4 waits, this took more than 3 minutes. | T5 is a timer of 60 s from the first RNR. |

The tests `T30.RecordingLengthBits` and `T30.T5EndsTheBusyReceiver`
(`dsp/test/fax_test.cpp`) check these corrections.
