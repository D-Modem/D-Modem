# V.8 and V.34: technical details

This page gives the technical details for [V.8 and V.34](v34.md). Read that overview first. This page gives the names in the code, the clauses of the Recommendations, the numbers and the test lists.

## Where the code is

| File | What it holds |
|---|---|
| `dsp/dp_v34.cpp` | the start-up: V.8, phase 2, the echo canceller, retrains, renegotiations, modem-on-hold |
| `dsp/v34_modem.cpp` | the primary channel's training signals and its receiver |
| `dsp/v34_data.cpp` | data mode: shell mapping, the trellis codes, precoding |
| `dsp/v34_tables.cpp` | the constants: the superconstellation, the rates of Table 10/V.34, the PP sequence |

## V.8

V.8 is the exchange at the start of the call. In V.8, the modems agree on a modulation.

- The answering modem sends **ANSam**: 2100 Hz, amplitude modulated at 15 Hz, with a phase reversal each 450 ms.
- The calling modem sends **CM**. The answerer replies with **JM**, and the caller ends with **CJ**. The three signals go on V.21 (300 bit/s FSK).
- Our CM offers V.34, V.32bis, V.22bis, V.23 and V.21. Our JM offers the modulations of this list that the CM of the remote modem has.

### When V.34 is not chosen

- **Calls.** The modem answers a JM without V.34 with CJ. After 75 ms
  without signal (8.1.2/V.8), the call continues in the best modulation
  that the JM has. The order is V.32bis, V.22bis, V.23, V.21. An FSK
  caller starts its carrier at that point, and the answerer waits for
  it. The PCTel modem accepts CJ only with the gap after it.
- **Answers.** A CM without V.34 gets its JM. After CJ and 75 ms, the call continues in the best modulation of that CM, on its pump, without the answer tone and without automode.
- A CM can have none of our modulations, or a V.32 calling modem can
  send its 1800 Hz AA tone. Then the modem gives the call to the V.32bis
  pump.

### A forced V.21 caller

With `AT+MS=21`, a calling modem gives a 2100 Hz answer tone to the V.8 pump (`dp_v8_first()` in `dsp/dsp_glue.cpp`):

- If the tone is ANSam, the pump sends a CM with only V.21. A JM that has V.21 gets CJ, and the call continues in V.21. Our carrier starts after the 75 ms gap. We connect on 400 ms of the mark of the answerer (its JM came on the same channel).
- In these conditions, the call goes back to the V.21 caller, as before
  the modem tried V.8. The conditions are plain ANS (a tone that ends
  early, or a tone without the AM), no JM, or a JM without V.21.
- `DSP_V8_LOWSPEED=0` always gives the call back.

Only V.21 does this. The other low speed modulations connect without V.8. After V.8, the PCTel and HSF modems, as the answerer, use opposite sides of the two rates of V.23.

### ANSam at a different frequency

Some routers replace ANSam with a plain 2100 Hz tone. The firmware of the AVM FRITZ!Box 6591 (161.08.26) does this on calls between an analogue or ISDN port and VoIP. The router replaces the tone from 0.3 s to 0.8 s after its start, and its own tone has no amplitude modulation. A calling modem that did not identify ANSam before that does not send CM. Then the call continues in V.32bis, or it fails.

The router replaces only a tone from 2094 Hz to 2106 Hz. Thus with the FRITZ!Box quirk (`AT+QRK=fritzbox` or `DMODEM_QUIRKS=fritzbox`, refer to [Line equipment quirks](../quirks.md)), our ANSam is at 2090 Hz. The modulation and the phase reversals do not change. These results are for 2090 Hz:

- The Smart Link, Agere, SM56, PCTel, HSF, Broadcom, ESS, Intel 537EP and 3Com modems connect in V.34 or V.90 with ANSam at 2090 Hz.
- The ESS modem does not identify ANSam at 2106 Hz or higher.
- The PCTel modem connects with 2086 Hz to 2092 Hz. It does not connect with 2084 Hz, 2085 Hz, 2094 Hz or 2095 Hz.

`ansam_hz()` in `dsp/dp_v34.cpp` selects the frequency in this sequence:

1. `DSP_V8_ANSAM_HZ=<Hz>`, from 2085 Hz to 2115 Hz (V.25 permits ± 15 Hz for the plain answer tone). The answerer logs a value out of this range, and does not use it.
2. 2090 Hz with `MODEM_QUIRK_FRITZBOX` in `MDMPRM_QUIRKS` (`+QRK`).
3. 2100 Hz, as V.8 specifies (2100 Hz ± 1 Hz).

Disable T.38 in the router. If not, the router can change the call to T.38 fax when ANSam ends.

The NSE tone watch of `dmodemd` (`frontend/dmodemd/rtp_nse.cpp`) is set to 2100 Hz. It finds the tone and its phase reversals from 2085 Hz to 2115 Hz too, thus it sends NSE 192 and NSE 193 (echo canceller off) to a Cisco gateway. At 10 Hz from 2100 Hz, the phase of the tone changes by 36° in each block of 10 ms. A reversal is then 144° or more, and the limit is 120°.

Tests:

- `V8Ansam.Frequency` (pump_test) measures the frequency of our ANSam at the caller. It is 2100 Hz with no setting, 2090 Hz with the quirk, the value of `DSP_V8_ANSAM_HZ` before the quirk, and 2100 Hz for a value out of the range. V.34 connects in each case.
- `Nse.AnsamOffFrequency` (rtp_nse_test) finds NSE 192 and 193 at 2085 Hz, 2090 Hz, 2110 Hz and 2115 Hz.
- `Core.Quirks` (core_test) examines `+QRK`, `DMODEM_QUIRKS` and `MDMPRM_QUIRKS`.

### Automode fallback without V.8

As in V.32bis Annex A, a caller that gets no answer falls back one step at a time. Each step occurs after 3 s:

1. V.32bis falls back to V.22bis.
2. V.22bis falls back to V.21 after 3 s more of USB1 (the unscrambled ones of V.22) with no answer.
3. V.21 falls back to V.23.
4. V.23 falls back to Bell 103.

FSK callers wait for the mark of the answerer.

A Bell 103 caller usually identifies the unscrambled ones of V.22 (2250 Hz) as the 2225 Hz mark of its answerer. It answers with its own mark (1270 Hz). 100 ms of that tone, in all of these stages, changes to Bell 103 immediately.

## Automode of the caller

- A 2225 Hz answer tone tells that the answerer is a Bell answerer. The modem distinguishes it from the 2250 Hz unscrambled ones of V.22 over 200 ms. The caller operates Bell 212A. If no scrambled ones come back in 1.5 s, it operates Bell 103.
- After a 2100 Hz tone without ANSam, the V.32bis caller goes to
  V.22bis on unscrambled ones. It goes to V.21 on a 1650 Hz mark, or to
  V.23 on a 1300 Hz mark.
- FSK callers do a check that the mark is at their own frequency, because the mark of V.21 demodulates as a V.23 mark.

## Phase 2

Phase 2 exchanges the INFO0 and INFO1 frames, measures the round trip delay and probes the line.

- **Control channel.** INFO0 and INFO1 go on the 600 baud DPSK control channel. The receiver looks for the frames, by their sync and CRC, at all sampling phases, not only at the timing that it follows. This is important because the INFO1 of the remote modem comes at a new phase after its probing signals, and the timing can slip at its start.
- **Round trip delay.** Tones A and B and their phase reversals measure it.
- **Line probing.** L1 and L2 are 21 tones at multiples of 150 Hz (Table
  17/V.34: 150 to 3750 Hz, without 900, 1200, 1800 and 2400 Hz). The
  probe gives the SNR (signal-to-noise ratio) after equalization for
  each symbol rate. It uses the received level of each tone and the
  noise between successive periods. Thus, clock offsets have no effect
  on it. A frequency offset of the line (an analogue carrier system)
  turns all the tones by the same angle from one period to the next. The
  probe measures this angle from the spectra of successive periods, and
  it tells the offset (`probe frequency offset` in the log). If the
  offset is 0.05 Hz or more, the probe turns each period back by the
  offset before it compares the periods and before it adds the tones.
  Thus, the offset is not noise for the probe. With 7 Hz of offset, the
  probe gives the same rates as without. Before, 3 Hz of offset gave
  2400 bit/s on a line good for 33600 bit/s. The probe also removes a
  phase jitter of the line before it counts the noise. A slow phase
  change moves each tone of a period in proportion to the quadrature of
  that tone in the period before. The probe fits this movement by least
  squares (a constant, and a sine and a cosine of a half cycle and of
  one cycle in the period) and subtracts it. The receiver has a
  predictor that follows such a jitter (see "Phase jitter"), thus the
  jitter is not noise for the probe. The probe counts the noise in the
  band of each symbol rate only, when that noise is much less than the
  noise of all the line (`PROBE_BAND_NOISE`). Thus, the hum of the power
  supply (50 Hz or 60 Hz with harmonics, below the band) does not
  decrease the rate. The samples of phase 2 go through a high pass
  filter at 200 Hz (`PROBE_HP_HZ`, Butterworth, 8th order). These are
  the samples of the tone detectors, the control channel and the probe.
  No signal of phase 2 and no band of a symbol rate is below 240 Hz. A
  strong tone below the band that is not a multiple of 150 Hz is
  different in each probe period. Examples are 100 Hz, or the 16 2/3 Hz
  of a railway supply. Without the filter, the probe counted it as noise
  in all the band.

### The selection of the symbol rate

The answerer selects the symbol rate that gives the highest data rate at the two ends, in the limits that the INFO0c of the caller offers:

- 3429 baud only when the caller supports and allows it.
- At 3000 and 3200 baud, a carrier on which the caller can transmit: the low carrier if it can, if not the high carrier.

A caller retrains on an INFO1a that asks for an item that its INFO0c did not allow.

`DSP_V34_INFO0=<hex>[,a|,c]` sets bits 12:19 of our INFO0 (the symbol rates and carriers) on the two sides, or only on the answerer (`a`) or the caller (`c`). It is for tests.

2400 bit/s is available only at 2400 baud (Table 10/V.34). The modem does not offer a symbol rate whose SNR cannot send 4800 bit/s. Thus, a very noisy line connects at 2400 baud, and does not fail.

### Probe tones above 3300 Hz

Some analogue modems use the level of the high L1/L2 tones to check if
the line is digital. When the tones near 3750 Hz are too low, these
modems request V.34 (INFO1a) or decline K56flex (INFO1c). Through a
PAP2T, the L1 of the iMac G3's Conexant modem was 18 dB lower at 3750 Hz
than at 3300 Hz. For an XP laptop's modem on the same PAP2T, the
difference was 14 dB. The G3's modem always chose V.34.
`DSP_V34_PROBE_HF_DB=<dB>` increases the tones above 3300 Hz, linearly
in dB, to the given value at 3750 Hz. The total level does not change.
With 6 dB, the G3's modem chooses V.90 (38666 bit/s on the same line
where V.34 gave 33600 bit/s). This is not in the recommendations. The
tones of L1 and L2 have the same amplitude (10.1.2.4 and Table 17/V.34).
V.90 uses them without change (8.2.4/V.90). The default is 0.
`V34ProbeHf` of pump_test measures our L1 and L2 at the answerer with 12
dB. The 3750 Hz tone is 12 dB higher than the 3300 Hz tone, and the
total level is the same as with 0 dB.

### Recovery of a lost INFO0

An INFO0 can fail to get through. Then the modem that did not receive
it hears the tone of the other modem. It repeats its own INFO0
(11.2.2/V.34, 9.2.1.2/V.90). In our code (`info0_resend()` and
`info0_more()` in `dsp/dp_v34.cpp`):

- While we send our tone (B, or A when we answer), our INFO0 goes out
  again, with no gap between the frames. This occurs when the INFO0 of
  the remote modem comes again. It also occurs when the tone of the
  remote modem comes for 500 ms without its INFO0.
- When we have the INFO0 of the remote modem, ours acknowledges it (bit 28).
- We continue to repeat until an INFO0 of the remote modem acknowledges ours, or until 250 ms go by without one. We send a maximum of 16 INFO0s.
- If an INFO0 acknowledges ours, we send ours one more time, because the HSF modem repeats its INFO0a until ours acknowledges it.
- Only the INFO0s of the remote modem that arrive 400 ms or more after our last one count. The INFO0s that it sent before ours got to it tell us nothing.
- After the quick connect of V.92, we send INFO0d one more time to the
  first INFO0a of the analogue modem after the end of our INFO0d. Refer
  to [V.92 quick connect](v92-details.md#v92-quick-connect).
- After such a recovery, the answerer reverses tone A only when the INFO0s of the caller have stopped for 100 ms (tone B, 11.2.1.2.3/V.34).

Repeated INFO0s, and the signal that follows one, can look like an INFO1 frame (with a correct sync and CRC). Thus, the modem does not accept a candidate whose first 45 bits are an INFO0 frame as INFO1.

Before we added this recovery, we sent INFO0d again only after the quick connect of V.92. A remote modem that did not receive ours waited in phase 2 until the call stopped. No peer repeats its INFO0 in a call where nothing is lost.

`DSP_V34_LOSE_INFO0=[a|c]` sends our first INFO0 with an incorrect CRC bit, on the two sides, or only on the answerer or the caller. It is for tests: `V34LoseInfo0` of pump_test, and `agere_34_lose_info0`, `pctel_v90_lose_info0` and `hsf_v90_lose_info0` in interop_test. The Agere, SM56, PCTel and HSF modems, and the original library as caller, all recover with us. The original library as answerer accepts no INFO0c after a bad one. Its log has "info0 CRC not received properly" for each.

### Recovery of a lost INFO1c

The analogue modem of a V.90 call (the V.34 answerer in phase 2) can lose our INFO1c (INFO1d). An iMac G3's internal Conexant modem (firmware V2.300) did this on most calls through a Linksys PAP2T. Then it sends INFOMARKSa: binary ones on its control channel, with a phase reversal at each symbol (10.1.2.3.6/V.34). We recover as 11.2.2/V.34 specifies (9.2.1.2.6 and 9.2.2.2.4/V.90, which V.92 keeps):

- Our caller waits for INFO1a for 700 ms and one round trip after the end of our INFO1c. If INFO1a does not come and the remote sends INFOMARKSa (24 ones in a row), the caller sends tone B and INFO1c again (11.2.2.1.6/V.34). The log shows `INFOMARKSa, INFO1c again (n)`. The 2 symbols of tone B before INFO1c are its phase reference, as for the first INFO1c. After 3 tries, the caller retrains (11.5.1.1/V.34). The clause also permits this response.
- The remote can use our second INFO1c as tone B and retrain (11.2.2.2.4 and 11.5.2.2/V.34). Thus, when tone A comes after the remote is silent, our caller retrains (11.5.1.2/V.34). The log shows `tone A after INFO1c again`. Without this gap, tone A is not a retrain, because the answerer sends tone A while it waits for INFO1c (11.2.1.2.8/V.34).
- Our answerer waits for INFO1c for 2000 ms and two round trips after
  tone B (11.2.1.2.6/V.34). If INFO1c does not come, the answerer sends
  INFOMARKSa until INFO1c comes (11.2.2.2.4/V.34). The log shows `no
  INFO1c, INFOMARKSa`. Tone B for 267 ms during INFOMARKSa is a retrain
  from the caller. The V.34 answerer responds to the retrain
  (11.5.2.2/V.34). V.90's analogue modem does not retrain. It stops
  INFOMARKSa and sends tone A. It does phase 2 again from its tone A
  phase reversal (9.2.2.2.4, then 9.2.2.1.3/V.90). The log shows `tone B
  for INFOMARKSa, phase 2 from tone A (n)`. The clauses specify more
  than 50 ms of tone B. We wait longer, because the bits of an INFO1c
  can look like tone B to our detector.
- A remote that loses each INFO1c retrains until the profile timeout stops the call. Thus, after 4 retrains (or, for V.90's analogue modem, 4 new phase 2s) in a row for a lost INFO1c, our modem stops the call, as for V.90 (`v90a_fail()`). The log shows `4 retrains for INFO1c, giving up`. An INFO1 from the remote sets the count to 0.

`DSP_V34_INFO1_RESEND=0` disables the recovery on the two sides. Then the caller waits for INFO1a, and the answerer waits for INFO1c, until the call stops.

`DSP_V34_LOSE_INFO1=[n][a|c]` sends our first n INFO1cs with an incorrect CRC bit. Without n, it is 1. Only the caller sends INFO1c. Thus `a` has no effect. It is for tests: `V34LoseInfo1` of pump_test, and `open_v90a_lose_info1` and `agere_v90_lose_info1` in interop_test. Our answerer (V.34, and V.90 as the analogue modem) sends INFOMARKSa, and the call connects after our second INFO1c. The Agere modem sends INFOMARKSa. It uses our second INFO1c as tone B and retrains. The call connects after the retrain. With `DSP_V34_INFO1_RESEND=0`, these calls do not connect. With n = 1000, the caller retrains 4 times and then stops the call (`V34LoseInfo1.RetrainsThenGivesUp`). With n = 4, the caller retrains after its third INFO1c again. Our answerer hears tone B during INFOMARKSa and responds to the retrain. The call connects after the retrain (`V34LoseInfo1.AnswererTakesToneBAsRetrain`). `open_v90a_lose_info1_tone_b` in interop_test does the same with V.90: our analogue modem does phase 2 again with no retrain, and the call connects with V.90.

### No L1 after the reversals

After the reversals of phase 2, the caller waits in `P2C_SILENCE` for the L1 of the answerer. The answerer waits in `P2A_SILENCE` for the L1 of the caller. If L1 does not come in 3 s (`P2_L1_WAIT_MS`), the modem retrains. The log shows `retrain 1 (phase 2: no L1)`. Before, the modem waited until the start-up timeout (S7). This limit is not in V.34.

`DSP_V34_NO_L1=1` makes the answerer of phase 2 send silence in place of its first L1 and L2. It is for tests: `V34Phase2` of `v34_p2_l1_test`. With V.34, the two modems retrain and connect. With V.90, the call connects at V.34, because that loopback has no PCM network: V.90 fails there also with no retrain. In interop_test, which has the network, V.90 connects after the retrain.

### An L1 before the answer to our B-bar

A USR 5637 caused the wait for L1 after the recovery of a lost INFO0, on lines with a round trip of 291 ms or more. Recordings of its calls (through an ATA, round trip 325 ms) show what it does:

1. After its last INFO0, the USR sends tone A for about 290 ms. It does not reverse tone A.
2. Then it sends L1. It does not wait for our B-bar.
3. Our tone B is still on the line. Thus the USR stops L2 after about 30 ms. It sends tone A for 50 ms, reverses it, and is silent. It waits for our L1.

Before, our caller took the start of L1 for the A-bar, sent B-bar and waited in `P2C_SILENCE`. The detector of L1 counts only in that state. Thus it did not see the L1 that had come. The next reversal of the USR gave a round trip of 169 to 176 ms. Then the two modems waited for each other until the retrain after 3 s. With a round trip of 220 ms, the B-bar gets to the USR before its L1, and phase 2 is correct.

Now the caller also takes L1 in `P2C_B`, `P2C_B_40` and `P2C_BBAR_10`, after the INFO0s (`l1_early_state()`). The log shows `remote L1 at ... ms, before the answer to our B-bar`. Then:

- The caller is silent (`P2C_SILENCE`). It does not measure the round trip from a reversal.
- It measures the probe from L1, from 30 to 150 ms, because L2 is too short.
- 155 ms after the start of L1, it sends tone B (`P2C_B2`). It does not take a reversal in the 170 ms of L1 as the answer.
- When it hears tone A after its own L1, it calculates the round trip. Our answerer sends tone A 465 ms after L1 comes. The log shows `round trip ... ms (from the remote's tone A after our L1)`.

`DSP_V34_EARLY_L1=<ms>` makes the answerer of phase 2 send tone A for that time after the INFO0s, then L1, with no A-bar. Its L2 stops when it hears tone B. Thus it does what the USR does. It is for tests: `V34Phase2.EarlyL1NoRetrain` and `V34Phase2.EarlyL1NoDelay` of `v34_p2_l1_test`, and `open_v90a_early_l1` in interop_test. The calls connect with no retrain.

## Phases 3 and 4

- **The sequences.** S, S-bar, PP, TRN, J, J', MP and E, as the original library sends them. TRN starts with a cleared scrambler, because the receiver of the original library trains on a copy of it.
- **S.** The receiver waits for S: 24 symbols in a row that repeat every other symbol, with the mean power of the last two at the trained level or more. The two symbols are measured together, not each one. Before the receiver trains, the Gardner timing loop can stay at a phase between the symbols of S for all of S. Then every other symbol is small. This occurred at about one start in three with the S of a USR 5637 through the high pass below. Before, each symbol had to be at the level, so S was not found, and the receiver waited until the remote retrained with tone A. With the USR through an ATA, 10 of 30 calls failed in this way, and none after the change. `pump_test`'s `V34S` tests give the receiver S with every other symbol small, and also signals that are not S.
- **The equalizer.** The receiver solves it by least squares over 1500 TRN symbols (`LS_LEN` in `dsp/v34_modem.cpp`). LMS is much too slow for the accuracy that 33600 bit/s needs on a band limited line.
- **The clock offset.** Two solutions in phase 3 and one in phase 4 measure the sample clock offset from the drift of the delay of the equalizer.
- **Timing.** From then on, the timing is decision directed. The error is calculated against the slope of the equalizer output. This operates for all constellations.
- **Tones below the band.** The primary channel receiver gets its samples through a high pass filter at 180 Hz (`RX_HP_HZ`, Butterworth, 4th order), after the echo canceller. The lowest band edge is 244 Hz (3429 baud). ETS 300 114 tests tones of 16 2/3, 25, 50, 100 and 150 Hz at -20 dBm, which can be stronger than the signal of the remote modem. The line transformer of a hardware modem removes most of them, but a soft modem has no transformer. `DSP_RXHP=0` removes the filter (for tests).
- **Short drops in TRN.** Over VoIP, a lost packet can make a drop of 20 to 60 ms in the TRN of phase 3, or in the CPt or CP of V.90 phase 4. The remote modem continues its signal after the drop. The signal detector goes OFF about 28 ms into a drop. Before, the receiver then went back to wait for S. But the remote modem does not send S again, so the remote modem retrained with tone A. Now the receiver keeps the TRN stage for 60 ms (`DROP_MAX_MS`) after the detector goes OFF (`V34Rx::drop_start()`). During the drop, `QamRx` does not adapt, no symbols go to the receiver, and a frame across the drop is discarded. If the signal comes back in this time, training continues. An S can then follow directly. If the signal does not come back, the signal is lost, as before. A WebTV box (an emulated New Plus over SIP, issue 386) retrained after a drop of about 30 ms in its CPt. `pump_test`'s `V34TrainingHole` tests (30, 40 and 50 ms in the TRN of phase 4) and the interop tests `hsf_v90_phase4_drop` and `open_v90a_phase4_drop` (40 ms toward the digital modem) did not connect, or retrained, before the change.
- **Phase jitter.** An analogue carrier system moves the phase of the signal at the frequency of its power supply (50 Hz or 60 Hz) and at harmonics. The carrier loop is too slow for this. Thus, the receiver (`QamRx` in `dsp/qam.cpp`, also for V.32bis) has a linear predictor of the carrier phase: 32 taps (`QAM_JIT_LEN`), adapted by normalized LMS from the phase errors of the last symbols. The predictor gets the phase through a high pass filter at 15 Hz, because slow changes are for the carrier loop. The receiver turns each symbol by the predicted phase only while the predictor removes half or more of the power of the phase movement. Thus, without jitter the predictor changes nothing. V.34 starts the predictor at TRN and keeps it in data mode. The detection of S and PP operates without it.

## Data mode

- **What is implemented.** Shell mapping, the superconstellation with
  expanded shaping, and differential encoding. The 16, 32 and 64 state
  4D trellis codes. High and low mapping frames, and the superframe sync
  inversions. This includes all rates and symbol rates of Table 10/V.34,
  with and without the auxiliary channel.
- **Trellis code selection.** We ask for the 64 state code (`V34_TRELLIS`). The original library sends the code that we ask for. It asks for the 16 state code itself.
- **Compatibility with the original library.** The trellis output of a 4D symbol is the low bit of the encoder state before that symbol. The inversion pattern starts at its bit 2J - 2. The 32 and 64 state encoders use the same inputs as the `Convolve32` and `Convolve64` tables of the original library.
- **Viterbi decoder.** The receiver uses a Viterbi decoder over the states of the code, with a decision delay of 32 4D symbols (`V34_TB`). For the equalizer and the timing, it still uses the nearest point.
- **Coding gain.** The decoder gains 3 to 4 dB over decisions on the
  nearest points. With the 16 state code, the bit error rate stays
  below 1e-5 at all symbol rates. The SNR for this is 3 dB for each bit
  for each symbol, plus 4 dB. The 32 and 64 state codes need 0.5 to 1 dB
  less. The rate selection asks for 2 dB more than that.

### Precoding (9.6.2/V.34)

- The transmitter precodes with the coefficients that the MP of the remote modem asks for.
- The receiver asks for precoding when it gains 1 dB or more (`V34_PRECODE_MIN`). The coefficients are the third order linear predictor of the error of the equalizer after training. Thus, the error through 1 + H(z) is white.
- In data mode, the equalizer of the receiver then includes 1 + H(z). It makes decisions on the channel output points y(n) over the full grid. It uses a copy of the precoder of the remote modem on the decided points to recover u(n).
- The original library precodes when we ask it to. Its signal decodes without errors with the coefficients that we calculate and also with stronger ones.
- `DSP_V34_PRECODE_MIN=<dB>` asks for precoding from that gain (a test; the default is 1 dB).

### Non-linear encoding (9.7/V.34)

- When the MP of the remote modem asks for it (Θ = 0.3125), the transmitter warps the precoded points. The Agere modem asks for it. The original library does not.
- The transmitter then scales the warped points back to the power that they had without it, as the note in 10.1.3/V.34 tells. The scale is the square root of the mean power of the constellation divided by the mean power of its warped points. The modem calculates it in the same way as `frame_power` calculates the mean power.
- The Agere receiver removes that scale with a table of the same values (to 1/512) before its non-linear decoder. Without the scaling, it decodes nothing above 24000 bit/s.
- Our receiver can reverse it. It applies the inverse of the warp (Newton's method on the magnitude) before its decisions. With precoding, it adds back the p(n) of the precoder from the soft history of x(n). Its equalizer adapts against the warped decision.
- By default, our receiver does not ask for it, because over a G.711 line it measured no gain. `DSP_V34_NONLINEAR=1` asks for it in each MP, and `0` never asks for it (tests: `V34NonLinear` of pump_test over µ-law, with and without precoding).

### Pre-emphasis (5.4/V.34)

- The transmitter filters its phase 3, phase 4 and data signals with the filter that the INFO1a, INFO1c or INFOh of the remote modem asks for. Each filter is a 47 tap linear phase FIR designed on the template of Figures 1 and 2. Indices 1 to 5 tilt the band linearly in dB. Indices 6 to 10 lift its top. The filter keeps the power that the signal has without it.
- At each symbol rate, the probing of the receiver calculates the SNR after equalization that each filter gives (the harmonic mean over the probe tones in the band). It asks for the best filter when it gains 0.5 dB or more over no filter.
- On a line whose loss increases with the frequency, the 3000 Hz tone of L1 can arrive 7 dB below its share. The modem still accepts it as L1.
- `DSP_V34_PREEMPH=<index>` asks for that filter where the rate allows it, and `0` for no filter (tests: `V34PreEmphasis` of pump_test on a sloped line, and `V34PreEmphasisIndex`).

### Auxiliary channel (8.3/V.34)

- When the two MPs set bit 28, each direction sends 200 bit/s more: the
  rates of Table 10/V.34 for N × 2400 + 200 bit/s (`v34_aux_rates`). W
  bits in each data frame (8, or 7 at 2743 and 3429 baud) go unscrambled
  in I1 of the first 4D symbol of some mapping frames. The pattern of
  Table 9/V.34 selects these frames.
- No user of it is available now. When it is enabled, we send ones, as an idle clear secondary channel does (Annex A).
- `DSP_V34_AUX=1` sets bit 28. `2` also sends a PRBS (x^15 + x^14 + 1) in it, and logs the bits received and their errors at the end of the call (tests: `V34Aux` of pump_test). Without these settings, it stays disabled.

### Other options

- **16 point training.** A J of 0x89B0 from the remote modem asks for TRN, MP and E in the 16 point constellation in phase 4. (MP then has 4 bits for each symbol, and E is 5 symbols.) The receiver accepts the two types of J, and the transmitter follows the J of the remote modem. We send the 4 point J.
- **Asymmetric rates.** The modems keep the two rates only when the two MPs set bit 50. If not, the two directions use the lower rate.

## Echo canceller

The echo canceller (`V34Echo` in `dsp/dp_v34.cpp`) is a real pass band NLMS filter on the line samples. Its structure is the same as that of the echo canceller in the V.34 of Agere (`agrmodemlib.o`, which we read for reference):

- A **near end** part over the last 27 ms of our signal (`EC_NEAR_LEN`, 256 samples).
- A **far end** part over 27 ms around the echo from the hybrid of the other end (`EC_FAR_LEN`).
- One error, which the two parts share.

**Training.** The two parts train while our own phase 3 sequences go out and the remote modem is silent. The caller waits until the J of the answerer stops. The step size starts large and decreases: 0.5 for the first 300 ms, 0.2 up to 600 ms, then 0.05.

**Adaptation stops.** The error can be much more than the error that
the training left. This is the first signal of the remote modem, before
we have seen it. Then the parts stop adapting. They also do not adapt in
data mode. The canceller does not count those samples in the echo that
it removed. When it counted them, the Su of the remote modem made a
canceller that had removed 35 dB look like a canceller of 3 dB, and the
canceller disabled itself.

**Measurement of the result.** At the end of the training, the canceller measures how much echo it removed. If this is less than 6 dB, the canceller is bypassed, because it can only add noise. (This occurs if there is no echo to cancel, as on a 4-wire network, or if the remote modem did not stay silent.) `DSP_EC=0` always bypasses it (for tests). As the analogue modem of V.90, it also solves the near part by least squares on the stored training (`ls_solve()`). It keeps that solution when it removes more echo than NLMS did. `ls_store()` adds the sums of the normal equations as each sample arrives, thus `ls_solve()` only solves them (issue 388). The result is the same, bit for bit.

**Retrains.** After a retrain, it trains again from the start.

**Phase roll of the far echo.** The far echo goes through the network
two times. If the network has analogue carrier systems, the frequency
offsets of the two directions add. Then the phase of the far echo turns
slowly. ETS 300 114 tests a roll of 0.2 Hz. A filter with fixed taps
cannot cancel such an echo. Thus, the far part uses our signal and its
quadrature (a Hilbert transformer of 63 taps, `EC_HILB`), turned by an
angle. A second order loop moves the angle so that the error decreases.
The loop operates only during the training:

- For the first 250 ms of the far part's training (`EC_ROLL_WAIT`), only
  the taps train. If the loop starts at the same time as the taps, the
  two work against each other. Then a short training gives a worse
  result than a canceller without the loop.
- If the loop finds a roll below 0.03 Hz (`EC_ROLL_MIN`) after 600 ms, the angle stops, and the taps alone hold the echo.
- At the end of the training, a roll counts only if it is larger than a limit. The limit is 1.5 Hz for a training of 4800 samples and decreases for a longer training. A short training leaves a false roll in the loop.
- In data mode, the angle continues at the frequency that the training found. The largest roll is 2 Hz.

The log line `the far echo's phase rolls at <Hz>` gives the result.

**Search for the far echo.** The modem correlates the residual of the near part with our scrambled signal at all delays up to 1.7 s (`EC_HIST`). Over VoIP, the echo comes back after the network delay.

**V.32bis.** The pump of V.32bis (`dsp/dp_v32.cpp`) uses the same canceller (`V34Echo`, declared in `dsp/v34_echo.h`) as a second stage after its own near echo canceller of 128 taps. The second stage trains during the TRN of V.32bis, while the remote modem is silent. It searches for the far echo, and it stays on only if it found a far echo and removed 3 dB or more. Without a far echo, the samples go through unchanged. If there is no memory for it (260 kB), V.32bis operates without it. `DSP_V32_FAR=0` removes it (for tests).

**Phase 2.** The tone detectors of phase 2 listen exactly on a bin of the 64 sample probe period, where the echo of our own L1/L2 has nothing. The reversal detector does not use the symbol timing.

## Retrains

In data mode, a modem goes back to phase 2 in these conditions:

- It loses the signal of the remote modem for 30 ms.
- It hears the tone A or B of the remote modem in place of data.
- Its mse (mean squared error) stays above the value that all rates need for a second (only from 5 s into data mode).

A retrain starts at the tones: 70 ms of silence, then tone A or B. The INFO0s do not change. The modems probe the line again and train again. The link (V.42) continues at the new rates without a new CONNECT. There is no INFO0 from which to find the symbol timing of the control channel. Thus, the receiver gets it from the tone reversals.

`DSP_V34_RETRAIN=<ms>[a|c]` makes the answerer (`a`), the caller (`c`) or the two modems start a retrain after that time in data mode (a test).

### Tone A against the 1800 Hz tone

The caller of the retrain sends tone B and waits for tone A (2400 Hz) or INFO0a. The Agere, Broadcom and HSF modems answer with tone A plus an 1800 Hz tone of the same power. The tone detector (`rt_tone()`) removes the 1800 Hz tone (`mate_g`) from the power that tone A must be above. Without this, it identified their answer as no tone A, and the retrain failed.

### Early reversals

The caller does not accept a reversal that it sees before tone A, or in
20 ms after its start, as the reversal of the answerer (`rt_since`). The
change of the data of the remote modem to tone A can look like a
reversal. When the caller accepted it as the reversal of the answerer,
it stopped tone B while the answerer still waited for it. Then the two
timed out. Our V.90 analogue modem waits 200 ms for it. This occurred in
about one call in five of `open_v90a_retrain`.

If a retrain does not complete before its timeout (15 s), the modem starts a retrain again, a maximum of two times (`RT_TIMEOUTS`), before it ends the call. This is for interference that stays for some seconds, such as the tone of ETS 300 114 that goes through the band. The count starts again when the modem is in data mode. V.90, V.92 and K56flex do not use this.

## Retrains and renegotiations on request

The core asks for one with `MDMPRM_LINK_REQ`: 1 for a retrain, 2 for a rate renegotiation. The DTE starts them with:

- `ATO1` (retrain) and `ATO3` (renegotiation), from online command mode (`Modem::at_O()` in `core/at.cpp`).
- The `<EM><rtn>` and `<EM><rrn>` of V.80 in synchronous access mode.

The pump polls the request each 160 samples in data mode (`link_req_poll()`, as the modem-on-hold request). It sets it back to 0 when it starts. Thus, the core counts the retrain as a retrain of the DTE. The core accepts the request only online, and only with V.34, V.90 or V.92 (`Modem::link_req()` in `core/modem.cpp`).

- A renegotiation asks for the rate that the mse gives (`reneg_rate()`), not more than `MDMPRM_MAX_RX_RATE` (the `<rx>` of the `<EM><rate>` of V.80).
- In V.90 and V.92 calls, it is their own renegotiation (9.6/V.90, 9.8/V.92), as the digital or the analogue modem.

### Rate caps

- The highest rate of `+MS` (`MDMPRM_MAX_RATE`) sets the limit of the rates at which our MP offers to send.
- `MDMPRM_MAX_RX_RATE` sets the limit of the rates at which it offers to receive. It is the highest rate of `+MS` unless V.80 set a value. It is never below the lowest rate of the symbol rate.
- The call operates at the lower of the MP rates of the two modems.

## Loop timing

The caller sends its symbols on the clock of the answerer:

- It follows the offset that its receiver measures from the signal of the remote modem (`clock` in the log).
- The transmit clock moves to it by a maximum of 2e-7 for each sample.
- It starts when the timing is fixed and the offset is more than 80 ppm, because a smaller offset is in the tolerance of all modems. Then it stays on for the remaining part of the call.
- The connect message tells this (`on the remote's clock`).

The codec of a SmartUSB56 operates about 140 ppm off. Without loop timing, a USR Courier as answerer lost our signal after a slip of one symbol (2 s) into data.

`DSP_V34_LOOP_TIMING=0` disables it. The answerer keeps its own clock. Only one side follows, because two sides would follow each other.

## Rate renegotiation (11.6/V.34)

**Decrease.** A modem asks for a lower rate when its data mode mse stays above the value for its receive rate with a margin for 300 ms. (The margin is 0.2, in units of the spacing of the signal points, `V34_RN_DOWN`.) It does not do this in the first 2 s of data mode. The sequence is:

1. S for 128 symbols, then S-bar.
2. TRN.
3. MP with the new rate that it can receive, then MP'.
4. E, and data at the new rates.

The equalizers do not change. The equalizer from before the 1 + H(z) of
the precoder goes back in. It is the best equalizer of the training. If
its mse never became that good, it is the equalizer into which 1 + H(z)
went. It never puts 1 + H(z) on the last equalizer.

The rate decreases by the number of steps that the mse asks for (about 3 dB for each bit for each symbol for each step).

**Increase.** It increases one step at a time, up to the rate at which it started, when the mse has room for the next rate for 10 s.

**Answers.** A modem that hears the S of the remote modem in data mode answers in the same way, with the rate that its own mse gives.

**Retrain in place of a renegotiation.** The modem retrains and does not renegotiate in these conditions:

- The mse became worse by 6 dB or more (four times the good mse). The line has changed, possibly in the two directions.
- It already receives at the lowest rate of the symbol rate (4800 bit/s above 2400 baud, and the upstream of V.90).
- The renegotiation does not end with E in 3 s plus three round trips.
- The remote modem sends its tone.

**Cleardown.** An MP with no rates is a cleardown (11.7/V.34), and the call ends. We start one when the core hangs up in data mode: S for 128 T, S-bar for 16 T, then MP with no rates until the MP and MP' of the remote modem are in. We answer the cleardown of the remote modem in the same way. The core waits for it (up to 2.5 s plus three round trips) before it drops the line. ATI11 shows "Remote cleardown" when the remote modem started it. With V.42, the two modems hang up when the DISC arrives, and their two cleardowns meet. `DSP_V34_CLEARDOWN=0` drops the line without a cleardown (tests: `V34Cleardown` of core_test).

**Other modems.** The original library and the Agere modem answer our renegotiations (the original library with a type 0 MP). The Agere modem starts its own renegotiations on errors.

`DSP_V34_RENEG=<ms>:<N>[a|c]` makes the answerer (`a`), the caller (`c`) or the two modems start one after that time in data mode, to receive at N × 2400 bit/s (a test).

## Not implemented

- A user of the auxiliary channel (the secondary channel of Annex A).
- The selection of non-linear encoding from the line (we ask for it only when a setting tells us to).

## Half-duplex (clause 12, for fax)

`v34_hdx_create()` (`v34.h`) makes a half-duplex V.34 modem for T.30
Annex F fax. Its host gives and receives the bits through `V34HdxHost`.
For class 2 and 2.0, the host is the T.30 machine (`t30_v34.cpp`). For
class 1.0 (T.31 V.34 data mode), the host is the fax engine
(`fax_class1.cpp`). Refer to [the fax details](fax-details.md#class-10-v34-half-duplex). In half-duplex mode, V.8 never
falls back to a different pump. The T.30 machine continues with V.21 in
its place.

The call has these steps:

1. **V.8.** CM and JM send the half-duplex bit (0x80 in the first
   modulation octet) and the T.30 call function: 0x81 to send, 0xA1 to
   poll. The modem that sends the pages is the *source*. The other modem
   is the *recipient*.
2. **Phase 2.** The source and the recipient probe in one direction
   only. INFOh gives the source the symbol rate, the carrier, the
   pre-emphasis and the training length (12.3/V.34).
3. **Phase 3.** The source sends S, S-bar, PP and TRN, and the recipient
   trains on them.
4. **The control channel** (`v34_cc.cpp`, 10.2.4/V.34) operates at
   1200 bit/s. It starts with PPh, ALT, MPh and E (12.4/V.34). It comes
   back with Sh, S-bar h, ALT and E after each turn of the primary
   channel (12.6/V.34).
5. **The primary channel.** `v34_hdx_primary()` disables the control
   channel (4 symbols of ones). After 70 ms, the source sends S, S-bar,
   PP and two frames of ones (B1). Then it sends the bits of the host
   until the host returns -1, then 35 ms of ones (12.5/V.34). The
   recipient finds S with the receiver that it trained in phase 3. It
   accepts 20 ms without the signal as the end.

The receiver of the control channel keeps its gain, timing and equaliser
while the primary channel has the line. It adapts only on decisions that
look correct. Thus, the signal of the primary channel does not disturb
it.

At the start of the signal, the receiver sets the phases of its loops
(`V34CcRx::acquire()`). The timing loop does not move from a point half
a symbol from the correct phase. The carrier loop does not move from a
point between two constellation points, because no decision there is
good enough to adapt on. Line noise moves the loops from these points.
On digital silence (samples of exactly 0), the loops can stay there, and
the start-up fails.

- Symbols 9 to 16 of the signal: if the power between the symbol
  instants is higher than the power at the symbol instants, the timing
  moves half a symbol.
- Symbols 17 to 24: the symbols to the fourth power give the carrier's
  phase error. An error of more than 22.5 degrees is corrected at once.
- If the signal stops before it has its level, or a signal that is 4
  times stronger comes before PPh or Sh, the receiver starts again. The
  first signal was the end of another signal, or noise.

The transmitter sends one MPh at least before E. The remote's MPh can
come before our MPh starts, and the remote waits for our MPh.

**Tests.** `V34Hdx.CallerSends` and `V34Hdx.AnswererSendsToAPoll` operate
two modems that are connected to each other. They send messages on the control channel in the two
directions, and two pages, each about 3 s at 31200 bit/s.
`V34Hdx.DigitalSilence` starts the control channel on a line without
noise, at each of the 16 phases of the line's delay to a symbol.

**Not implemented:** a change of the rate of the primary channel between
pages.
