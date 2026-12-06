# T.38: technical details

This page gives the IFP packets, their coding, UDPTL, the data rate
management and the SDP parameters of T.38 (11/2015). For a summary,
refer to [T.38](t38.md).

## The IFP packet (7.2, Annex A)

An IFP packet has a type, and for data a list of fields.

| Item | Values |
|---|---|
| Type | `t30-indicator` (Table 3) or `t30-data` (Table 4) |
| Indicators | no-signal, CNG, CED, V.21 preamble, V.27 ter 2400/4800 training, V.29 7200/9600 training, V.17 7200 to 14400 short and long training. Version 1 and later: V.8 ANSam, V.8 signal, V.34 control channel, V.34 primary channel, V.34 CC retrain, V.33 12000/14400. |
| Data types | V.21, V.27 ter 2400/4800, V.29 7200/9600, V.17 7200 to 14400. Version 1 and later: V.8, V.34 primary rate, V.34 CC 1200, V.34 primary channel, V.33. |
| Field types (Table 5) | hdlc-data, hdlc-sig-end, hdlc-fcs-OK, hdlc-fcs-BAD, hdlc-fcs-OK-sig-end, hdlc-fcs-BAD-sig-end, t4-non-ecm-data, t4-non-ecm-sig-end. Version 1 and later: cm-message, jm-message, ci-message, v34rate. |

## The coding (Annex A, ASN.1 aligned PER)

| Item | Coding |
|---|---|
| First octet | Bit 7: a data field follows. Bit 6: t30-data, else t30-indicator. Bit 5: an extension value. Bits 4 to 1: the value. |
| Extension value | Bit 4 is 0, then 6 bits: bits 3 to 0, and bits 7 and 6 of the next octet |
| Field count | A length determinant (one octet below 128) |
| Field, version 0 | Bit 7: data follows. Bits 6 to 4: the type. A field without data leaves the low half of the octet to the next field. |
| Field, version 1+ | Bit 7: data follows. Bit 6: an extension. Bits 5 to 3: the type. |
| Field data | The length less 1 in two octets, then the octets |
| Bit order (§7.1.1) | The first bit on the line is the MSB of each octet |

## The data – §7.4, §7.5

- An HDLC frame goes without flags, bit stuffing and FCS. A field
  hdlc-fcs-OK (or hdlc-fcs-BAD) ends each frame.
  hdlc-fcs-OK-sig-end ends the last frame of the signal.
- A V.21 packet has 7 octets of frame data at most. A longer frame goes
  in more packets.
- T.4 data (and TCF on UDP) goes as t4-non-ecm-data, with
  t4-non-ecm-sig-end at the end.

## The data rate management – §8

| Method | Use |
|---|---|
| Method 1 | The receiving gateway makes the TCF. Used for TCP, optional for UDP. |
| Method 2 | The TCF goes through to the far fax machine. Mandatory for UDP. |

## UDPTL (9.1, Annex A)

| Item | Coding |
|---|---|
| Sequence number | 2 octets, 0 to 65535, one more for each packet |
| Primary IFP packet | A length, then the IFP packet |
| Error recovery | A choice bit: 0 secondary IFP packets, 1 FEC |
| Secondary packets | A count, then each packet before with its length, newest first. The sequence numbers are contiguous. |
| FEC (fec-info) | `fec-npackets` (n) as an INTEGER: a length, then the octets of the value. Then a count (m), then each FEC message with its length. |

A gateway need not send redundant packets. A receiving gateway can
ignore them.

## The FEC (Annex C)

| Item | Rule |
|---|---|
| FEC message | The exclusive OR of n IFP packets, each one with zeros at the end to the length of the longest (C.2) |
| The packets of message I (1 to m) | In the packet with sequence number S: S - I, S - I - m, and to S - I - (n - 1) m (C.2.2, Figure C.3) |
| Repair | If one packet of a message is lost, the exclusive OR of the message and the other packets gives it again |
| Negotiation | `t38UDPFEC` in SDP. A gateway that receives FEC must also receive redundancy (§9.1.3). |

## TPKT on TCP and RTP – §7.1.3, §9.2

| Item | Rule |
|---|---|
| TPKT (RFC 1006) | Before each IFP packet: 3, 0, then the length of the packet with its header in 2 octets. Versions 1 and higher only. |
| RTP (RFC 3550) | One IFP packet in each RTP packet. A dynamic payload type, mapped to `t38/8000` (MIME type `audio/t38`). The marker bit is 0. The RTP sequence number replaces the UDPTL sequence number. |
| RTP error recovery | Redundancy of RFC 2198 or FEC of RFC 5109, if both gateways negotiate it |
| SDP | The transport field of the `m=` line: `udptl`, `TCP` or `RTP/AVP` (D.2.3) |

## V.34 fax – §10

| Step | Packets |
|---|---|
| V.8 (§10.1) | The answering side sends the `v8-ansam` indicator, not `ced`. The calling side sends a `v8` data packet with `cm-message`: one IA5 character, the profile of Table 8. Profiles 3 and 4 are V.34 and G3 (3 sends, 4 receives). The answering side replies with `jm-message`: "A0" (ACK), or "N0", "N1" or "N2" (Table 9). |
| The rate (§10.2) | The receiving side sends `v34-pri-rate` data with a `v34rate` field: 3 IA5 digits of the rate in units of 100 bit/s ("336" is 33600 bit/s) |
| Control channel (§10.3.1) | The `v34-CC-1200` indicator, then HDLC frames as `v34-CC-1200` data. Flags go between the frames, not silence. |
| Primary channel (§10.3.2, §10.3.3) | The source sends the `v34-pri-ch` indicator, then the ECM frames as `v34-pri-ch` data. At the end, it sends the `v34-CC-1200` indicator (§10.3.4). |
| Retrain (§10.2.2) | The `v34-CC-retrain` indicator, then a new `v34-pri-rate` |
| Version (§10.4) | Version 3 and later. A device sends these signals only to a device of version 3. |

## The SDP parameters (Annex D)

| Parameter | Meaning |
|---|---|
| `T38FaxVersion` | The version. The answer gives the same or a lower version. |
| `T38MaxBitRate` | The fastest modulation |
| `T38FaxRateManagement` | `localTCF` (method 1) or `transferredTCF` (method 2) |
| `T38FaxMaxBuffer`, `T38FaxMaxDatagram` | The buffer and the largest UDPTL packet of the end that sends the parameter |
| `T38FaxUdpEC` | `t38UDPNoEC`, `t38UDPRedundancy` or `t38UDPFEC`. If the answerer supports the offered value, it gives the same value in the answer. |

## T.38 in D-Modem

| Item | D-Modem |
|---|---|
| Coding (`dsp/t38.cpp`) | IFP packets in version 0 and in versions 1 to 3. UDPTL with redundancy or with FEC. TPKT (`t38_tpkt_encode()`, `TpktRx`) and RTP (`RtpT38Tx`, `RtpT38Rx`). |
| Transport (`dmodem.h`) | `t38_transport` of `dmodem_fax_config`: `DMODEM_T38_UDPTL`, `DMODEM_T38_RTP` (with `t38_rtp_pt` and `t38_rtp_ssrc`) or `DMODEM_T38_TPKT`. For TPKT, `dmodem_fax_t38_rx()` takes the octets of the TCP stream in pieces of any size. |
| RTP, received | The CSRCs, a header extension and padding are skipped. A packet of a different payload type is not used. A gap in the sequence numbers goes to the T.30 machine as lost packets. |
| Terminals | The T.30 machine (`dsp/t30.cpp`), Class 1 (`dsp/fax_class1.cpp`) and Class 2 (`dsp/fax_class2.cpp`). Each sends the signals as packets at the speed of the modulation. |
| V.21 packets | 7 octets of frame data at most |
| TCF | Method 2 (`transferredTCF`) |
| SDP (`frontend/dmodemd/sip.cpp`, `frontend/ari/sip.cpp`, `frontend/freeswitch/mod_dmodem.c`) | Version 0 to 3, `T38MaxBitRate:14400`, `T38FaxMaxDatagram:400`. `T38FaxUdpEC` (UDPTL only): the offered value for `t38UDPNoEC`, `t38UDPRedundancy` and `t38UDPFEC`, else `t38UDPRedundancy`. |
| Transport, `dmodemd` (`frontend/dmodemd/sip.cpp`, `sip_modem.cpp`) | dmodemd accepts an `m=image` line on `udptl`, on `TCP` or `tcptl` (TPKT), and on `RTP/AVP` with an `a=rtpmap` of `t38/8000`. `SIP_T38=tcp` or `SIP_T38=rtp` sets the transport that dmodemd asks for. Other values ask for UDPTL. |
| TCP connection (RFC 4145) | dmodemd asks with `a=setup:actpass` and `a=connection:new` on a listening port. It connects if the answer gives `passive` or no `a=setup`, else it waits for the connection. To an offer of `actpass` or `passive`, it answers `a=setup:active` with port 9 and connects. To an offer of `active` or of no `a=setup`, it answers `a=setup:passive` and waits for the connection. If the connection fails or closes, the call ends. |
| TCP version | TPKT is in versions 1 and higher only. dmodemd asks for TCP with version 3. It refuses a TCP offer of version 0 (488). |
| RTP payload type | dmodemd asks with payload type 96. In an answer, it uses the payload type of the offer. It sends with the payload type of the far end, and it uses only received packets of its own payload type. The RTP timestamp is the time of the fax engine at 8000 Hz. dmodemd asks for RTP with version 3. |
| Redundancy | Sent when the far end gives `t38UDPRedundancy`. Received and used to recover lost packets. |
| FEC, sent | Sent when the far end gives `t38UDPFEC`. Each packet has one FEC message (m = 1) of the 3 packets before it (n = 3). The first packets have FEC of fewer packets. |
| FEC, received | A lost packet is made again from the FEC of the next packet that arrives, if that FEC message lost only that packet. D-Modem does not use the FEC of a packet if n × m is more than 32. |
| FEC message length | The length of the longest packet. C.2.1 adds 2 octets, but it does not give their contents. spandsp and Asterisk also use the length of the longest packet. |
| FEC order | spandsp and Asterisk put the FEC messages of a packet in the opposite order: their first message is I = m. With one message (m = 1), the two orders are the same. Thus, D-Modem sends one message only. When it receives more than one message, D-Modem finds the order from messages for which it has all the packets. Until it knows the order, it does not use these messages. |
| V.34 fax (`t38_v34_create()` in `dsp/t38.cpp`) | The T.30 machine as a T.38 terminal with V.34 half-duplex (T.30 Annex F), when `t30_config.t38_v34` (`dmodem_fax_config.t38_v34` with version 3) is set. The answering side sends `v8-ansam`, ACKs a CM of profile 3 to 6, and gives the rate 33600 bit/s. The calling side sends the CM of profile 3 (it sends) or 4 (it polls), and uses the rate it gets, 33600 bit/s at most. The frames of both channels go as HDLC data at the rate of the channel. |
| V.34 fallback | Answering: no CM in 6 s, or a CM of profile 1 or 2 (then "N1"). Calling: a `ced` indicator or V.21 before the JM, a JM that is not an ACK, or no JM in 5 s. Then the call continues with V.21 and the fax modulations. The SIP programs do not enable V.34 over T.38. |
| Not implemented | V.34 over T.38: turn-around polling (§10.3.5), the manual entry with CI (§10.3.6), and a rate change by `v34-CC-retrain` (D-Modem takes it as the control channel indicator). The redundancy (RFC 2198) and the FEC (RFC 5109) of RTP. RTCP for T.38 over RTP. `dmodem-ari` and `mod_dmodem` negotiate UDPTL only: Asterisk and FreeSWITCH do not offer T.38 over `TCP` or `RTP/AVP`. |

The tests `T38Ifp.*`, `T38Udptl.*` and `T38Pair.*`
(`dsp/test/t38_test.cpp`) check the coding and send fax calls over
T.38. The tests in `dsp/test/class1_t38_test.cpp` and
`dsp/test/t38_spandsp.cpp` send calls between D-Modem and its own
Class 1, and between D-Modem and spandsp. The CI sends T.38 calls
through Asterisk and FreeSWITCH.

## Corrections (2026-11)

| Error | Correction |
|---|---|
| An answer to a `t38UDPNoEC` offer gave `t38UDPRedundancy` (D.2.3: the same value, when the answerer supports it) | The answer gives `t38UDPNoEC` |
| For a far end with `t38UDPFEC`, D-Modem sent no redundancy, but its answer said `t38UDPRedundancy` | It sends redundancy (Table D.2: either scheme) |
| D-Modem did not send FEC (Annex C). Its answer to a `t38UDPFEC` offer gave `t38UDPRedundancy`. It used only the primary packet of a received FEC packet. | It sends and receives FEC. Its answer to a `t38UDPFEC` offer gives `t38UDPFEC` (D.2.3). |
| D-Modem had no V.34 over T.38 (10): on T.38, a V.34 fax machine used V.17 | The T.30 machine sends and receives V.34 fax over T.38 with V.8, the rate, the control channel and the primary channel of clause 10 |
| D-Modem had no TCP (TPKT) and no RTP transport for T.38 (§7.1.3, §9.2) | The library sends and receives T.38 over TPKT and over RTP |
| dmodemd refused an offer of T.38 over `TCP` or `RTP/AVP` (D.2.3), and it asked for UDPTL only | dmodemd accepts all three transports. `SIP_T38=tcp` and `SIP_T38=rtp` ask for TCP and for RTP. |
| `mod_dmodem` (FreeSWITCH) sent no error recovery to a far end with `t38UDPFEC`, and its answer did not give `T38FaxUdpEC` | It sends FEC, and its answer gives `t38UDPFEC` |

The tests `T38Sdp.UdpEc`, `T38Udptl.FecEncoding`,
`T38Udptl.FecRecovers`, `T38Udptl.FecBurst`, `T38Udptl.FecOtherOrder`
and the `_fec` cases of `T38Pair.SendsTheDocument`
(`dsp/test/t38_test.cpp`) check these corrections. The tests
`T38Tpkt.Stream`, `T38Rtp.Packets`, the `_rtp` and `_tpkt` cases of
`T38Pair.SendsTheDocument`, and `DmodemFaxT38.Fec`, `DmodemFaxT38.Rtp`
and `DmodemFaxT38.Tpkt` (`dsp/test/dmodem_fax_test.cpp`) check the
transports. The `_v34_` cases of `T38Pair.SendsTheDocument` and
`DmodemFaxT38.V34` check V.34 over T.38 and its fallback. The test
`dmodemd_t38_transport` (`frontend/dmodemd/test/t38_transport_test.py`)
sends a fax frame each way between dmodemd and a scripted far end over
TCP and over RTP. In it, the far end asks for T.38, and dmodemd also
asks. It also checks that dmodemd refuses TCP of version 0.
