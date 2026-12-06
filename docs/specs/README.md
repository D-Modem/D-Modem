# ITU-T Recommendations

This page gives the standards (ITU-T "Recommendations") that D-Modem
implements, and the location of each one in the code.

ITU-T publishes them free of charge at itu.int. But ITU-T does not let persons share
copies. Thus, they are not in the repository. To download the current English edition of each
standard into this folder, run `docs/specs/fetch.sh` (`fetch.sh V.34 T.30` downloads only those two).
Then the "Local copy" links in the table operate.

For a description of each standard in our own words, refer to
[the standards in Simplified Technical English](../standards/README.md).

| Recommendation | Subject | In D-Modem | Local copy |
|---|---|---|---|
| [G.711](https://www.itu.int/rec/T-REC-G.711) | PCM of voice frequencies (µ-law, A-law) | the network codec of V.90/V.91/V.92, netsim, the PBX modules | [G.711.pdf](G.711.pdf) |
| [T.4](https://www.itu.int/rec/T-REC-T.4) | Group 3 facsimile: MH, MR coding | `dsp/t4.cpp` | [T.4.pdf](T.4.pdf) |
| [T.6](https://www.itu.int/rec/T-REC-T.6) | MMR coding | `dsp/t4.cpp` | [T.6.pdf](T.6.pdf) |
| [T.30](https://www.itu.int/rec/T-REC-T.30) | Group 3 facsimile procedures, ECM | `dsp/t30.cpp` | [T.30.pdf](T.30.pdf) |
| [T.31](https://www.itu.int/rec/T-REC-T.31) | Class 1 fax AT commands | `dsp/fax_class1.cpp` | [T.31.pdf](T.31.pdf) |
| [T.32](https://www.itu.int/rec/T-REC-T.32) | Class 2 and 2.0 fax AT commands | `dsp/fax_class2.cpp` | [T.32.pdf](T.32.pdf) |
| [T.38](https://www.itu.int/rec/T-REC-T.38) | Fax over IP: IFP packets, UDPTL | `dsp/t38.cpp`, `dsp/t30.cpp` (T.38 terminal), `frontend/ari/` | [T.38.pdf](T.38.pdf) |
| [T.82](https://www.itu.int/rec/T-REC-T.82) | JBIG bi-level image coding, the QM arithmetic coder | `dsp/jbig.cpp` | [T.82.pdf](T.82.pdf) |
| [T.85](https://www.itu.int/rec/T-REC-T.85) | JBIG (T.82) for fax pages, with ECM | `dsp/jbig.cpp`, `dsp/t30.cpp` ([fax-details.md](../dsp/fax-details.md#t85-jbig-pages)) | [T.85.pdf](T.85.pdf) |
| [T.42](https://www.itu.int/rec/T-REC-T.42) | Colour fax's CIELAB (JPEG mode, with T.4 Annex E) | `dsp/jpeg.cpp`, `dsp/t30.cpp` ([fax-details.md](../dsp/fax-details.md#t42-jpeg-colour-and-grey-scale-pages)) | [T.42.pdf](T.42.pdf) |
| [T.43](https://www.itu.int/rec/T-REC-T.43) | Lossless colour and grey-scale fax (JBIG bit-planes, with T.4 Annex G) | `dsp/t43.cpp`, `dsp/jbig.cpp`, `dsp/t30.cpp` ([fax-details.md](../dsp/fax-details.md#t43-lossless-jbig-colour-and-grey-scale-pages)) | [T.43.pdf](T.43.pdf) |
| [T.44](https://www.itu.int/rec/T-REC-T.44) | Mixed raster content (MRC), modes 1 to 4: text in bi-level masks (JBIG2 in mode 4) over JPEG, T.43 or T.45 layers (with T.4 Annex H, T.30 Annex J) | `dsp/t44.cpp`, `dsp/t30.cpp` ([fax-details.md](../dsp/fax-details.md#t44-mixed-raster-content-pages)) | [T.44.pdf](T.44.pdf) |
| [T.45](https://www.itu.int/rec/T-REC-T.45) | Run-length colour encoding (the colour tags of T.44 mode 4) | `dsp/t45.cpp` | [T.45.pdf](T.45.pdf) |
| [T.88](https://www.itu.int/rec/T-REC-T.88) | JBIG2 bi-level image coding (the 2000 edition: itu.int has no PDF of the 2018 edition) | `dsp/jbig2.cpp` | [T.88.pdf](T.88.pdf) |
| [T.89](https://www.itu.int/rec/T-REC-T.89) | The JBIG2 profiles for fax (the masks of T.44 mode 4) | `dsp/jbig2.cpp`, `dsp/t44.cpp` | [T.89.pdf](T.89.pdf) |
| [T.434](https://www.itu.int/rec/T-REC-T.434) | Binary file transfer format (BFT, with T.30 Appendix V) | `dsp/t434.cpp`, `dsp/t30.cpp` ([fax-details.md](../dsp/fax-details.md#binary-files-t434)) | [T.434.pdf](T.434.pdf) |
| [V.8](https://www.itu.int/rec/T-REC-V.8) | Start-up: ANSam, CM/JM/CJ | `dsp/dp_v34.cpp` | [V.8.pdf](V.8.pdf) |
| [V.13](https://www.itu.int/rec/T-REC-V.13) | Simulated carrier control | `core/v13.cpp` (S48) | [V.13.pdf](V.13.pdf) |
| [V.17](https://www.itu.int/rec/T-REC-V.17) | 14400 bit/s fax modem | `dsp/fax_modems.cpp` | [V.17.pdf](V.17.pdf) |
| [V.21](https://www.itu.int/rec/T-REC-V.21) | 300 bit/s FSK | `dsp/dp_fsk.cpp`, V.8 and fax HDLC | [V.21.pdf](V.21.pdf) |
| [V.22](https://www.itu.int/rec/T-REC-V.22) | 1200 bit/s DPSK | `dsp/dp_v22.cpp` | [V.22.pdf](V.22.pdf) |
| [V.22bis](https://www.itu.int/rec/T-REC-V.22bis) | 2400 bit/s QAM | `dsp/dp_v22.cpp` | [V.22bis.pdf](V.22bis.pdf) |
| [V.18](https://www.itu.int/rec/T-REC-V.18) | Text telephones: 5-bit, DTMF, EDT, Bell 103, V.23, V.21, V.18's mode, automoding | `dsp/dp_text.cpp` | [V.18.pdf](V.18.pdf) |
| [V.23](https://www.itu.int/rec/T-REC-V.23) | 1200/75 bit/s FSK | `dsp/dp_fsk.cpp` | [V.23.pdf](V.23.pdf) |
| [V.25](https://www.itu.int/rec/T-REC-V.25) | Answer and calling tones | `dsp/dp_callprog.cpp` | [V.25.pdf](V.25.pdf) |
| [V.26 bis](https://www.itu.int/rec/T-REC-V.26bis) | 2400/1200 bit/s on the switched network, with a 75 baud backward channel | `dsp/dp_v26bis.cpp` ([v26-details.md](../dsp/v26-details.md)) | [V.26bis.pdf](V.26bis.pdf) |
| [V.26 ter](https://www.itu.int/rec/T-REC-V.26ter) | 2400/1200 bit/s duplex on the switched network, with an echo canceller | `dsp/dp_v26.cpp` ([v26-details.md](../dsp/v26-details.md)) | [V.26ter.pdf](V.26ter.pdf) |
| [V.27ter](https://www.itu.int/rec/T-REC-V.27ter) | 4800/2400 bit/s modem (fax, 4-wire leased) | `dsp/fax_modems.cpp`, `dsp/dp_4wire.cpp` | [V.27ter.pdf](V.27ter.pdf) |
| [V.29](https://www.itu.int/rec/T-REC-V.29) | 9600 bit/s modem (fax, 4-wire leased) | `dsp/fax_modems.cpp`, `dsp/dp_4wire.cpp` | [V.29.pdf](V.29.pdf) |
| [V.32](https://www.itu.int/rec/T-REC-V.32) | 9600 bit/s duplex, trellis coded | `dsp/dp_v32.cpp` | [V.32.pdf](V.32.pdf) |
| [V.32bis](https://www.itu.int/rec/T-REC-V.32bis) | 14400 bit/s duplex | `dsp/dp_v32.cpp` | [V.32bis.pdf](V.32bis.pdf) |
| [V.33](https://www.itu.int/rec/T-REC-V.33) | 14400 bit/s on 4-wire leased circuits | `dsp/dp_4wire.cpp`, `dsp/fax_modems.cpp` | [V.33.pdf](V.33.pdf) |
| [V.8 bis](https://www.itu.int/rec/T-REC-V.8bis) | Identification and selection of a mode before V.8 (MR, CR, ES, MS, CL, ACK) | `dsp/v8bis.cpp`, `dsp/dp_v8bis.cpp` ([v8bis-details.md](../dsp/v8bis-details.md)) | [V.8bis.pdf](V.8bis.pdf) |
| [V.34](https://www.itu.int/rec/T-REC-V.34) | 33600 bit/s duplex | `dsp/dp_v34.cpp`, `v34_modem.cpp`, `v34_data.cpp` | [V.34.pdf](V.34.pdf) |
| [X.75](https://www.itu.int/rec/T-REC-X.75) | Packet-switched signalling (its LAPB, an ISDN data call's) | `link/lapb.cpp` (`+B2`, `docs/isdn.md`) | [X.75.pdf](X.75.pdf) |
| [V.42](https://www.itu.int/rec/T-REC-V.42) | Error correction (LAPM) | `link/lapm.cpp`, `link/hdlc.cpp` | [V.42.pdf](V.42.pdf) |
| [V.42bis](https://www.itu.int/rec/T-REC-V.42bis) | Data compression | `link/v42bis.cpp` | [V.42bis.pdf](V.42bis.pdf) |
| [V.44](https://www.itu.int/rec/T-REC-V.44) | Data compression (LZJH) | `link/v44.cpp` | [V.44.pdf](V.44.pdf) |
| [V.52](https://www.itu.int/rec/T-REC-V.52) | Test patterns (the 511-bit pattern). Withdrawn. Use O.153 | `core/v54.cpp` (`AT&T7`, `AT&T8`) | none (refer to the text after this table) |
| [O.153](https://www.itu.int/rec/T-REC-O.153) | Error performance measurement below the primary rate (the 511-bit pattern, 2.1/O.153) | `core/v54.h` (`Prbs9`), `core/v54.cpp` | [O.153.pdf](O.153.pdf) |
| [V.54](https://www.itu.int/rec/T-REC-V.54) | Loop test devices (loops 2 and 3) | `core/v54.cpp` (`AT&T`) | [V.54.pdf](V.54.pdf) |
| [V.58](https://www.itu.int/rec/T-REC-V.58) | Management information model for V-series DCEs (its test objects, V.250's `+T` commands; its codes in `AT#UD`) | `core/v58.cpp`, `core/modem.cpp` (`unimodem_diag()`) | [V.58.pdf](V.58.pdf) |
| [V.59](https://www.itu.int/rec/T-REC-V.59) | Managed objects for diagnostic information (V.250's `+TMO`) | `core/v59.cpp` | [V.59.pdf](V.59.pdf) |
| [V.80](https://www.itu.int/rec/T-REC-V.80) | Synchronous access mode (in-band DTE control) | `link/v80.cpp`, `core/modem.cpp` | [V.80.pdf](V.80.pdf) |
| [V.90](https://www.itu.int/rec/T-REC-V.90) | 56000 bit/s downstream, digital modem | `dsp/v90.cpp`, `dsp/dp_v34.cpp` | [V.90.pdf](V.90.pdf) |
| [V.91](https://www.itu.int/rec/T-REC-V.91) | PCM between two digital modems | `dsp/v91.cpp` | [V.91.pdf](V.91.pdf) |
| [V.92](https://www.itu.int/rec/T-REC-V.92) | Quick connect, modem-on-hold, PCM upstream | `dsp/v92.cpp`, `dsp/dp_v34.cpp` | [V.92.pdf](V.92.pdf) |
| [V.110](https://www.itu.int/rec/T-REC-V.110) | Rate adaption on an ISDN B-channel | `dsp/v110.cpp`, `dsp/dp_clear.cpp` | [V.110.pdf](V.110.pdf) |
| [V.120](https://www.itu.int/rec/T-REC-V.120) | HDLC rate adaption on an ISDN B-channel | `link/lapb.cpp`, `core/modem.cpp` (`+B2`) | [V.120.pdf](V.120.pdf) |
| [V.150.1](https://www.itu.int/rec/T-REC-V.150.1) | Modem-over-IP: modem relay (SSE, SPRT, the MoIP messages, SDP) | `dsp/dp_relay.cpp`, `frontend/dmodemd/v150.cpp`, `frontend/dmodemd/sip.cpp` ([v150-details.md](v150-details.md)) | [V.150.1.pdf](V.150.1.pdf) |
| [V.152](https://www.itu.int/rec/T-REC-V.152) | Voice band data over IP (`a=gpmd`) | `frontend/dmodemd/sip.cpp` | [V.152.pdf](V.152.pdf) |
| [V.250](https://www.itu.int/rec/T-REC-V.250) | AT commands | `core/at.cpp` | [V.250.pdf](V.250.pdf) |
| [V.61](https://www.itu.int/rec/T-REC-V.61) | Analogue simultaneous voice and data (ASVD): 4800 bit/s with speech, 14400 without | `dsp/dp_v61.cpp`, `dsp/v61_audio.cpp` ([v61-details.md](../dsp/v61-details.md)) | [V.61.pdf](V.61.pdf) |
| [V.70](https://www.itu.int/rec/T-REC-V.70) | Digital simultaneous voice and data (DSVD) | `dsp/dp_v8bis.cpp`, `link/v76.cpp` ([v70-details.md](v70-details.md)) | [V.70.pdf](V.70.pdf) |
| [V.75](https://www.itu.int/rec/T-REC-V.75) | DSVD's control: H.245's messages in V.76's frames | `link/v76.cpp`, `link/h245.cpp` | [V.75.pdf](V.75.pdf) |
| [V.76](https://www.itu.int/rec/T-REC-V.76) | A multiplexer on V.42 LAPM's procedures | `link/v76.cpp`, `link/lapm.cpp` | [V.76.pdf](V.76.pdf) |
| [G.729](https://www.itu.int/rec/T-REC-G.729) | CS-ACELP speech coding at 8 kbit/s; Annex A, its reduced complexity coder (DSVD's voice); Annex B, silence compression and comfort noise | `link/g729a_*.cpp`, `link/g729b.cpp` ([v70-details.md](v70-details.md#g729-annex-a)) | [G.729.pdf](G.729.pdf) |
| [H.245](https://www.itu.int/rec/T-REC-H.245) | Multimedia control messages (OpenLogicalChannel and others, in aligned PER) | `link/h245.cpp` | [H.245.pdf](H.245.pdf) |
| [V.251](https://www.itu.int/rec/T-REC-V.251) | AT commands for V.8 and V.8 bis (`+A8E`) | `core/at.cpp`, `core/modem.cpp` | [V.251.pdf](V.251.pdf) |
| [V.253](https://www.itu.int/rec/T-REC-V.253) | Voice AT commands | `dsp/dsp_glue.cpp` (voice) | [V.253.pdf](V.253.pdf) |

The software of G.729 (which includes its test vectors) is a separate download.
`docs/specs/fetch_g729.sh` puts the test vectors of Annex A and Annex B in `g729a/`.
There, `link/test/g729a_test.cpp` compares the coder of D-Modem with them,
bit for bit. Without the vectors, the test does not run. D-Modem uses only the vectors,
as data. The build does not build the reference code.

Annex A of V.42 is the alternative procedure (MNP 4). D-Modem
implements it (`link/mnp.cpp`). The ITU deleted it from V.42 in 2002. It is in the
superseded V.42 (10/96), `T-REC-V.42-199610-S` at itu.int
([link-details.md](../link-details.md#mnp)).

V.52 is withdrawn. Its only edition at itu.int is V.52 (12/72),
`T-REC-V.52-197212-W`, and itu.int has no PDF of it. Thus, `fetch.sh`
does not download V.52 by default. O.153 (10/92) is in force. Section
2.1 of O.153 gives the same 511-bit pattern: a shift register with 9
stages. The outputs of stages 5 and 9 are added modulo 2, and the result
goes back to stage 1. `Prbs9` in `core/v54.h` uses this pattern.

If a Recommendation has no edition in force, `fetch.sh` tries the
newest superseded or withdrawn edition and shows a warning. If
itu.int has no PDF of that edition, `fetch.sh` shows an error and
continues with the next Recommendation.

The Unimodem Diagnostics Command Reference Specification of Microsoft,
version 1.0 (2 July 1998), is in this folder as [umud10.rtf](umud10.rtf) and as
[umud10.pdf](umud10.pdf) (the same text, in PDF format). `AT#UD`
(`core/modem.cpp`, `unimodem_diag()`) obeys it. [UMUD 1.0](../proprietary/umud.md) describes it in
Simplified Technical English. Microsoft grants the
right to reproduce and distribute it to make hardware that complies
with it.

The proposal of D-Modem for a new Recommendation, "Draft new
Recommendation ITU-T V.cvm" (data over the speech paths of mobile
networks), is in this folder as [v_cvm.pdf](v_cvm.pdf). It has the form of an
ITU-T Recommendation, but ITU-T did not approve it. The D-Modem Authors
wrote it. Thus, the PDF is in the repository. `docs/cellular/build.sh`
builds it from its LaTeX source in [docs/cellular](../cellular/v_cvm.tex).
[The V.cvm proposal](../vcvm-spec.md) and
[its technical details](../vcvm-spec-details.md) describe it.
`AT+MS=VCVM` (`dsp/dp_vcvm.cpp`, [vcvm.md](../dsp/vcvm.md)) implements it.

These standards do not come from the ITU:

- V.ARC, the wideband mode of BinModem (`AT+MS=VARC`, `AT+MS=VARCP`,
  `dsp/dp_varc.cpp`).
  [V.ARC](../varc-spec.md) and [its technical details](../varc-spec-details.md)
  describe it.
- Bell 103 and Bell 212A (AT&T).
- Bell 202 caller ID (Telcordia GR-30).
- TIFF-F (RFC 3949).
- Contact ID (SIA DC-05, `dsp/dp_contactid.cpp`).
- The ETSI standards for terminals on the analogue PSTN (TBR 21,
  ES 203 021, ETS 300 001, ETS 300 114, ES 201 970, ES 201 187 and
  ES 201 235). ETSI publishes them free of charge. Refer to
  [the standards in STE](../standards/README.md#etsi-terminals-on-the-analogue-pstn).
- Fixed-line SMS (ETSI ES 201 912 protocol 1, `dsp/dp_sms.cpp`). Its messages are the SMS-SUBMIT and SMS-DELIVER of 3GPP TS 23.040, in the alphabets of TS 23.038 (`dsp/sms_pdu.cpp`).

Section references in the code and in these
documents, for example "9.6.2/V.34", refer to the editions that
`fetch.sh` downloads.
