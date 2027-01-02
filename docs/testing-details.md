# Building and testing the DSP: technical details

This page gives the technical details for [Building and testing](testing.md), the plain-English overview. Read the overview first. This page keeps the full details: the names in the code, the clauses of the Recommendations, the numbers and the test lists.

## Building

    cmake -B build                            # in the top directory
    cmake --build build

i386 is not necessary. D-Modem builds natively on x86_64, ARM and
other architectures, and links with `-lm`. Clang and GCC can both build
it.

Only the interop tests must have a 32-bit build (`-m32`, with 32-bit
libraries: `g++-multilib` on Debian or Ubuntu), because the original
library and the modems of the other vendors are 32-bit i386 code.
Without it, those tests do not run.

### Other C libraries

With a C library other than glibc (musl on Alpine, the C library of
Windows or of Apple), the test programs take the `rand()` sequence of glibc from
`dsp/test/libc_compat.h`. Then their noise and random fax pages are the
same values that we used to set the thresholds of the tests. With a different
sequence, some of the spandsp tests fail on musl. `libc_compat.h` is
included before each test source in `dsp/test/`. With glibc on Linux,
it is empty.

The `musl` job of CI builds and runs the offline tests on Alpine. There,
the tests must have `coreutils` (for `stdbuf`) and `tiff-dev` (for the headers of spandsp).

### Windows

A Windows build (MinGW-w64,
`-DCMAKE_TOOLCHAIN_FILE=platforms/windows/mingw-w64.cmake`) runs its tests under Wine: `ctest --test-dir build-win -L quick`. The
interop tests do not run there, because netsim is not built for Windows
([windows.md](windows.md)).

## Tests

### How to run them

    ctest --test-dir build -j16         # all of them (-j about four times the
                                        # processors: about 1.5 min on 4)
    ctest --test-dir build -L quick     # back-to-back pumps, libdmodem, fax
    ctest --test-dir build -R doc_check # every function has a comment above it
                                        # (cmake/doc_check.py; run it on its own as
                                        # python3 cmake/doc_check.py . [FILE...])
    ctest --test-dir build -L spandsp   # against spandsp (libspandsp-dev)
    ctest --test-dir build -L smartlink -j16  # calls between Smart Link's soft modem
                                              # (its original library) and this one,
                                              # data and class 1 fax (needs -m32)
    ctest --test-dir build -L agere -j16      # calls between the Agere soft modem
                                              # and this one
    ctest --test-dir build -L flaky     # only the known flaky tests
                                        # (-LE flaky: all but them)

There is one label for each peer for the interop calls:

| Label | The calls |
|---|---|
| `smartlink` | Smart Link's original library |
| `agere`, `sm56`, `pctel`, `hsf`, `broadcom`, `intel`, `ess` | the other vendors' soft modems |
| `courier` | the emulated USRobotics Courier V.Everything |
| `3com` | the emulated 3Com TC110 PC Card |
| `spanpeer` | spandsp's modems |
| `hda` | the open modem on an emulated HD-audio modem codec |
| `open` | two open modems |
| `ring` | netsim puts the call through as the exchange of each country does |
| `adaptive` | fax senders and data callers into the open modem, which answers with `AT+FAA=1` |

Other labels: `quick` (the offline tests), `spandsp` (the transmitters
and T.30 of spandsp against ours) and `alsa` (dmodemd on emulated
hardware). `osmocom` (V.110 against libosmocore, when it is configured),
`flaky` and `logs` (the tests of the log fixture itself).

Some tests need data that is not in the repository:

| Variable | The test | The data |
|---|---|---|
| `DMODEM_BINMODEM_PIPE` | The `varc_binmodem_*` tests and `VarcWideBinModem.*` (label `binmodem`) | The path of `binmodem-pipe`, a small program that runs BinModem 6.3.1 on a G.711 line, an L16 line or a sound card (`--rate`). It links BinModem, which is GPL-3.0, so it is not in the repository. Give it as a CMake variable. CMake gives it to `varc_wide_binmodem_test` in the environment. Without it, the tests are skipped (refer to [V.ARC in D-Modem](dsp/varc.md)). |
| `DMODEM_T88_CONFORMANCE` | `Jbig2.ConformanceStreams` | The directory of the 10 conformance streams of T.88 Annex K (`*.jb2`). ITU does not permit them in the repository. Each stream must decode, and `jbig2_recode()` must code it again to the same octets (refer to [T.88: technical details](standards/t88-details.md)). Without the variable, the test is skipped. |

### The flaky tests

`cmake/flaky_tests.cmake` lists the known flaky tests. Each is an
open intermittent problem, and most fail only on a loaded machine. They
run last, and one at a time:

- All other tests must have the fixture `dmodem_steady`. Its cleanup
  test `dmodem_flaky_gate` runs after all of them have stopped.
- The flaky tests depend on `dmodem_flaky_gate` and are `RUN_SERIAL`.
- Each keeps its own labels and also has `flaky`.
- When a flaky test runs alone (`-R`), it waits for nothing.
- A separate discovery finds the flaky cases of a gtest program
  (`TEST_FILTER`, CMake 3.22 and later; with older CMake, they run with
  the others).

When you correct one of them, remove it from the list. Put a new flaky
test on the list with its task number.

### Test names

The test programs are in `dsp/test/`. The test programs of the link
layer and the core are in `link/test/` and `core/test/`. The test
programs of dmodemd and the Windows driver are in
`frontend/dmodemd/test/` and `platforms/windows/winmodem/test/`.

Most of them are GoogleTest programs (the libgtest-dev of the system, or
downloaded when you configure). ctest runs each of their cases as a
separate test, with the name `<suite>/<Test>.<case>/<parameters>`, for example
`Line/PumpLoopback.DataBothWays/v34_echoes`. The names of the interop
calls are `<label>.<call>`, for example `agere.agere_v92_qc`. The other tests are
scripts and commands added directly to ctest (`doc_check`,
`float_check`,
`v44_preset_check`, `compress_bench_check`, the `dmodemd_*` Python
tests, and other items).

To run one test alone, use `ctest -R v34_echoes`, or run the program
directly with `--gtest_filter`.

### The test programs

**The data pumps and their parts** (`dsp/test/`, label `quick` if not
noted):

| Program | What it tests |
|---|---|
| `pump_test` | The data pumps back to back (`loopback.cpp`): each modulation on clean and noisy lines, at 8000 Hz, with clock offsets, gains and echoes; the answering automode. A side passes when it is connected and has carried a minimum of 90% of the bits that its rate permits from the CONNECT, at a maximum bit error rate of 1e-3 |
| `bits_test`, `g711_test`, `pcm_cp_test`, `v92a_su_test` | The fields and CRCs of `bits.h`; the two laws of `g711.h` (each octet back to itself, sign and magnitude); the PCM encoders on CPs that cannot carry their rate; the V.92 PCM upstream transmitter against other digital modems: the reversals of Su found in 6 samples at each phase, the magnitude bit of TRN2u first, a CPd with 128 taps |
| `voice_codec_test` | The sample formats of `+VSM` (`voice_codec.h`) |
| `dtmf_test` | The DTMF detector of `dsp.h` on the digits of the generator, through G.711, with twist, and by length |
| `call_tone_test`, `ring_detect_test` | The call progress tones that a voice dial hears (ringing, busy, answer tones) and the ring signal that a modem codec hears on hook (the `CallToneDetect` and `RingDetect` of `dsp.h`) |
| `ring_tones_test` | The tones of each country (`tones.cpp`, from the list of national tones of the ITU: dial, ringing, busy and congestion tones, the ring signal): the table, and the ring signal through `RingDetect` to the core, with a RING for each ring and the auto answer at S0=2 |
| `hw_test` | The hardware that the harnesses emulate (`hw/`), on a separate host: the bus masters of the ICH, and the commands and streams of the HD Audio controller with the Si3054 on it; the parts of the TMS320C5x that the Courier 3453B uses (the 8K mask ROM, the program RAM of its own, XF, BIO, the timer, the frames of the serial port, the interrupts) and the master clock of the Si3034; the receiver of the 80C186EB at its own rate, its timer gate and its interrupt pins |
| `rs_test` | The Reed-Solomon code (`rs.cpp`) |
| `k56flex_test` | The data mode encoder of K56flex into its decoder at each rate, pad, law and a set of robbed-bit patterns (refer to [K56flex](dsp/k56flex-details.md#5-data-mode)) |
| `k56flex_sm56` | The same encoder into the decoder of the SM56 client of Motorola, and our training against the digital-side transmitter that it carries (label `sm56`, 32 bit builds) |
| `sms_pdu_test` | The messages of fixed-line SMS (`sms_pdu.cpp`): SMS-SUBMIT and SMS-DELIVER against known encodings, the 7-bit alphabet with its escapes, UCS2, user data headers, the length limits |
| `vcvm_test`, `vcvm_startup_test`, `vcvm_data_test` | The signal set, start-up and data mode of V.cvm, through the codecs where the AMR libraries are installed (refer to [V.cvm](dsp/vcvm-details.md#tests)) |
| `vwb_test` | V.wb, the wideband mode (`vwb.h`): its FFT, QAM and interpolator. Then a caller and an answerer on a simulated bare pair at 96000 Hz (`vwb_line.cpp`: 24 AWG cable loss k·sqrt(f)·length, the transformers, white noise, interferers, -15 dB of hybrid echo, the clocks 100 ppm apart, a dropout). No errors on 0.5 to 5 km, with the rate lower when the length increases; through interferers; for two minutes with the clock offset in each direction; a retrain after the dropout; 48000 and 192000 Hz. The test shows the rates of each pair (`VWB_DEBUG=1` adds the logs of the modems) |

**The fax** (`dsp/test/`):

| Program | What it tests |
|---|---|
| `fax_test` | The class 1 modulations, T.4 and TIFF (also against the `tiffcp` of libtiff), and two T.30 machines back to back |
| `t38_test` | T.38: the encodings of the IFP packets (the two versions), the redundancy and the FEC of UDPTL, TPKT and RTP, and two T.30 machines over T.38 with lost packets |
| `class1_t38_test` | Class 1 over T.38: a DTE of the test goes through T.30 with the commands of the engine against our T.30 machine over T.38. It sends and receives, with ECM, the two packet versions, and T.38 after some time on the audio. The fields and times of the packets |
| `spandsp_test` (label `spandsp`) | The V.17 transmitter and T.4 encoder of spandsp into our receivers; our T.30 against the T.30 of spandsp, on the audio and over T.38 (its T.38 terminal) |

The details of the fax tests are in [Fax](dsp/fax-details.md).

**libdmodem** (`dsp/test/`, label `quick`):

| Program | What it tests |
|---|---|
| `dmodem_test` | Pairs of modems of libdmodem: retrains and renegotiations in data, V.91 across G.711 networks, the law of the network for each call, `dmodem.hpp` |
| `pos_test` | A point of sale transaction, the host and the terminal in turn (SDLC frames through the framed sub-mode of V.80, or the plain characters of VISA II), over V.29 FastPOS, V.22 and Bell 212A fast connect and plain V.22, with its time |
| `dmodem_fax_test` | The fax of libdmodem: a data modem that answers gives the call to a fax receiver; a fax over T.38 through the API, in UDPTL with lost packets (redundancy and FEC), in RTP and in TPKT, and in IFP packets (`t38_ifp`, as the channels of Asterisk have them) of a maximum of 72 octets, with a TCF over T.38 for each DCS, and with `t38_local_tcf` (`DmodemFaxT38.LocalTcf`) with none |
| `leased_call_test` | Leased lines under libdmodem at 9600 Hz on a simulated circuit with no exchange ([leased.md](leased.md)). Each voice band modulation on `AT&L1`; V.29, V.33 and V.27ter at each rate on `AT&L2`; the faster end that comes down; a dropout under LAPM; noise that brings V.33 down; a late answerer; a long cut and the call again; a reroute through which V.34 and V.32bis retrain (V.32bis does not with `DSP_V32_LOST=0`); a burst of noise. The loops 2 and 3 of V.54 with the self-test of V.52 (`AT&T`), refused loops, S18. The simulated carrier of V.13 (S48). V.91 on a 4-wire digital circuit (`AT&L2+MS=V91`, G.711 octets at 8000 Hz): the two laws, robbed bits, a late answerer, a short and a long cut. `LEASED_DEBUG=<level>` gives the log of libdmodem |
| `clear_call_test` | The clear 64 kbit/s channel (`AT+MS=CLEAR`): two modems on a simulated digital channel. CONNECT 64000 in the two directions; data through X.75 and through the link of the modem itself; a late answerer, no answerer, a nailed-up channel (`AT&L2`) that calls again; X.75 as T.90 and isdn4linux have it, through a dropout; the frames of PPP. `CLEAR_DEBUG=<level>` gives the log of libdmodem |
| `v110_osmo_test` (labels `quick`, `osmocom`) | V.110 against the implementation of libosmocore. Built only when `-DOSMOCORE_SRC=<libosmocore source tree>` (1.14 or later) is given |
| `dmodem_bridge_test` (not on Windows) | The bridge of the PBX modules (`frontend/pbx/dmodem_bridge.c`): many callers at the same time on the unix socket of one server. `BRIDGE_DEBUG=<level>` gives its log |
| `vwb_call_test` | V.wb under libdmodem at 96000 Hz with `AT&L1` (S0=1 answers with no ring): bulk data in the two directions through V.42, a retrain under LAPM, NO CARRIER and the call again automatically, each end behind the buffers of a host (the USB line of dmodemd: 20 ms frames, 4672 samples ahead), and refusal at 9600 Hz |

**The link layer and the core:**

| Test | What it tests |
|---|---|
| `g729a_test` (label `quick`) | The G.729 Annex A and B of D-Modem: the packing of the frames (speech and SID), a round trip, DTX on noise and speech bursts, and each Annex A and Annex B test vector bit for bit, encoder and decoder (does not run without the vectors of `docs/specs/fetch_g729.sh`) ([v70-details.md](specs/v70-details.md#g729-annex-a)) |
| `g729a_bcg729_test` (label `quick`, built only where libbcg729 is installed) | The coder against bcg729 in the two directions: each decodes the frames of the other as well as its own frames. bcg729 is GPL; only this test links it |
| `dsvd_audio_test` (label `quick`, not on Windows) | The `--dsvd-audio` command of dmodemd: `cat` gives back what it receives, a command that stops immediately |
| `link_test`, `core_test`, `core_equiv` (label `quick`) | The data link layer; the core; and the transcripts of the core against the `.expect` files of the scripts (from the old core of slmodemd, recorded from it; refer to [core.md](core.md)) |
| `compress_bench_check` (`compress_bench --check`) | The round trips of the compressors on text, binary, ANSI and noise at three flush intervals. `compress_bench <file>...` measures them ([link-details.md](link-details.md#compression-benchmark)) |
| `zstd_ref_test` (label `quick`) | zstd against the reference libzstd, in the two directions; built where libzstd is found |
| `v44_preset_check` (label `quick`) | The preset dictionary of V.cvm in `link/v44_preset.cpp` is Annex E of the Recommendation |
| `doc_check` (label `quick`) | Each function in the code has a comment above it |

**The interop calls** (`dsp/test/`, one program for each label):

| Program | What it tests |
|---|---|
| `smartlink_test`, `agere_test`, `sm56_test`, `pctel_test`, `hsf_test`, `broadcom_test`, `intel_test`, `ess_test`, `spanpeer_test`, `courier_test`, `3com_test`, `open_test`, `hda_test`, `ring_test`, `adaptive_test` | Calls between this modem and the others ([interop.md](interop.md)). `hda` is the open modem on an emulated HD-audio modem codec. In `ring`, netsim puts the call through as the exchange of each country does (dial tone, digits, ringing, busy and congestion tones). `adaptive` sends fax senders and data callers into the open modem, which answers with `AT+FAA=1`. All the calls are in one table in `interop_test.cpp`. Each program runs the calls of one label |

**dmodemd and the hardware** (`frontend/dmodemd/test/`):

| Test | What it tests |
|---|---|
| `dmodemd_alsa` (`alsa_test.py`, label `alsa`) | Two dmodemd on fake ALSA modem cards (alsa-lib plugins), which call each other through a simulated exchange: dial tone, DTMF, rings, caller ID, V.34, busy, a stall, a voice call ([hardware.md](hardware.md)). The first dmodemd has `--speaker` on the `file` plugin of alsa-lib: the file has the audio of the call until `CONNECT` ([speaker-details.md](speaker-details.md#tests)). A fake HD-audio hwdep device (`fake_hda_hwdep.cpp`, by `LD_PRELOAD`) checks the line settings of the Si3054 (`-c UK`, `AT+GCI`, RZ cleared off hook, a different chip not changed). Must have libasound2-dev |
| `dmodemd_usb` (`usb_test.py`, label `alsa`) | Two dmodemd on fake SmartUSB56s (`fake_st7554.cpp`, a libusb put in front of the real one by `LD_PRELOAD`) on the same exchange: the checks of the device, rings, V.34, busy, a voice call, disconnection ([hardware.md](hardware.md)). Must have libusb-1.0-0-dev |
| `dmodemd_agere` (`agere_test.py`, label `alsa`) | dmodemd on two fake Agere USB 2.0 soft modems (`fake_agere.cpp`) on the same exchange: the stream of the ROM, rings and caller ID, a call in each direction with text, pulse dialling, disconnection |
| `dmodemd_pico_line` (`pico_line_test.py`, label `alsa`) | The same on fake pico-serial Line sticks (`fake_pico_line.cpp`), with caller ID on hook, and the line settings of the country written to the DAA of the stick (`-c UK`, then `AT+GCI`) ([hardware.md](hardware-details.md#pico-serial-line)). Must have libusb-1.0-0-dev |
| `dmodemd_pico_wb` (`pico_wb_test.py`, labels `alsa` and `quick`) | Two dmodemd on fake pico-serial WB sticks (`fake_pico_wb.cpp`) at the two ends of a simulated bare pair, in real time at 96 kHz (`wb_pair.cpp`, built on `dsp/test/vwb_line.cpp`): the rates and gains of the stick, V.wb by default, `AT&L1`, a CONNECT above 50000 bit/s (148656 on this pair), the LINK LEDs, 32 kB in each direction through V.42, the hang-up, disconnection. It takes about 20 s and runs alone (`RUN_SERIAL`) ([hardware.md](hardware-details.md#pico-serial-wb-wideband-bare-pair)). Must have libusb-1.0-0-dev |
| `dmodemd_*_builtin` (label `alsa`) | On macOS (which has no `LD_PRELOAD`), and on Linux with `-DDMODEM_TEST_BUILTIN_FAKES=ON`: the USB, pico Line, pico WB and Agere tests with each fake linked into a separate dmodemd (`dmodemd_fake_st7554`, ...) instead of libusb. On Linux, their names are `dmodemd_usb_builtin` and similar names. On macOS, they keep the plain names |
| `dmodemd_usb_windows`, `dmodemd_pico_line_windows` (label `alsa`, a Windows build under Wine) | The two tests above with dmodemd.exe and the fake linked instead of libusb (`dmodemd_fake_*.exe`), its DTE on TCP, and the connections of the fakes relayed over TCP to the exchange of a Linux build (`usb_dte.py`, `fake_net.h`) ([windows.md](windows-details.md#usb-modems---usb)) |
| `dmodemd_clearmode` (`clearmode_test.py`, label `quick`) | The clear 64 kbit/s channel of dmodemd over SIP (the CLEARMODE of RFC 4040) against the SIP peer and clear channel of the script, with calls out and in |
| `dmodemd_srtp` (`clearmode_test.py --srtp`, label `quick`) | The same calls in SRTP; does not run in a build without SRTP |
| `dmodemd_red` (`clearmode_test.py --red`, label `quick`) | The same calls over a lossy trunk with RFC 2198 redundancy (the assured mode of V.152): `red/8000` and `a=maxmptime` in the offer and answer, one packet in three lost in each direction, and each lost packet made again from the subsequent packets |
| `dmodemd_ptime` (`clearmode_test.py --ptime10`, label `quick`) | The same calls with a far end of 10 ms packets: `a=ptime:10` in the answer, and `a=maxmptime:10` (with `a=ptime:20`) in the offer. No packet of dmodemd is longer than 10 ms (V.152 7.1.0.2) |
| `dmodemd_t38_transport` (`t38_transport_test.py`, label `quick`) | T.38 of dmodemd over TCP (TPKT) and over RTP against the SIP peer and T.38 far end of the script. The far end asks for T.38, and dmodemd asks (`SIP_T38=tcp`, `SIP_T38=rtp`). Each time, a fax frame goes in each direction between the DTE and the far end. A TCP offer of version 0 gets 488. The `T38FaxRateManagement` of dmodemd is `localTCF` on TCP and `transferredTCF` on RTP, and the answer to a UDPTL offer of `localTCF` gives `localTCF` |
| `dmodemd_accept` (`accept_test.py`, label `quick`) | The hosts that can send requests to dmodemd (`SIP_ACCEPT_FROM`), registered and anonymous. Also a large SDP with many formats, which rings, and an SDP with 65 media lines, which dmodemd refuses |
| `dmodemd_v150` (`v150_test.py`, label `quick`) | dmodemd with `SIP_V150=yes` against the SIP peer and V.150.1 gateway (SSE, SPRT) of the script, with calls out and in: the SDP lines, ANSam as events, `SSE:M`, `INIT`, `JM_INFO`, `CONNECT 33600`, a line in each direction, `CLEARDOWN` ([v150-details.md](specs/v150-details.md#tests)) |
| `dmodemd_nse` (`nse_test.py`, label `quick`) | dmodemd against the SIP peer of the script, which acts as a Cisco IOS gateway with `modem passthrough nse`. With `SIP_NSE` unset: X-NSE in the answer and in the offer, the NSE 192 of the script logged one time and sent back, and NSE 193 at the ANSam of the modem. With `SIP_NSE=no`: no X-NSE and no NSE packets |
| `V8bis.*` (`v8bis_test.cpp`, label `quick`) | The level of MRe, the messages of V.8 bis against their octets, the parameter trees parsed past the parts that are not read, the signals through their detector, the messages through V.21 and HDLC ([v8bis-details.md](dsp/v8bis-details.md#tests)) |
| `Core.Speaker*` (`core_test.cpp`, label `quick`) | The speaker of the program (`Options::speaker`): `ATM1` on until `CONNECT`, `ATM3` off while the modem dials, `ATM2` always on, `ATM0` never on ([speaker-details.md](speaker-details.md#tests)) |
| `Core.Dsvd*` (`core_test.cpp`, label `quick`) | Two modems with `AT+A8E=1,1,,1+DSVD=1`: V.8 bis selects DSVD, the data channel of V.76 carries the characters of the DTEs in the two directions, and the hang-up closes it; DSVD at the caller only: data and V.42; `Core.DsvdVoice`: with a voice path at the two ends, each end hears the tone of the other through G.729 Annex A together with the data, and the voice channel closes at hang-up ([v70-details.md](specs/v70-details.md#tests)) |
| `Core.V8bis*` (`core_test.cpp`, label `quick`) | Two modems with `AT+A8E=1,1,,1` at the two ends, or at one end: the transaction (MRe, CRd, CL, MS, ACK(1)) then V.8, or V.8 without it ([v8bis-details.md](dsp/v8bis-details.md#tests)) |
| `RtpRed.*` (`rtp_red_test.cpp`, label `quick`) | RFC 2198 redundancy (`rtp_red.h`): RED payloads built and read back, the layout of the RFC itself, timestamps that wrap, blocks that a header cannot hold, malformed payloads, and `a=fmtp` values |
| `Nse.*` (`rtp_nse_test.cpp`, label `quick`) | Cisco NSE (`rtp_nse.h`): the events of `a=fmtp` values, the payload, the 2100 Hz tone and its phase reversals in the audio of the modem (ANS, ANSam, a reversal inside a block), other signals that must not start passthrough, and the events that go back to the far end |
| `V150.*` (`v150_test.cpp`, label `quick`) | The codings of V.150.1, SPRT over a lossy network (sequence, acknowledgements, windows, retransmission) and two modem relay sessions: the start, the selected modulation, data in the two directions, the hang-up, compression refused ([v150-details.md](specs/v150-details.md#tests)) |
| `dmodemd_misdn` (`misdn_test.py`, label `quick`) | Two dmodemd on fake mISDN cards, which call each other through the ISDN network of the script: a clear channel call, an audio call at V.22bis, busy, no answer |
| `dmodemd_root` (`root_test.py`, label `quick`) | dmodemd started as root: it continues as nobody, saves its data file, and the group and link of its pty (kept by its own process) follow the new pty after the DTE hangs up, and are removed when it stops, also when it is killed. Does not run if ctest does not run as root (CI runs it with sudo) |
| `hda_modem_setup` (`hda_modem_setup_test.py`, label `quick`) | `hda-modem-setup` on a fake sysfs and kernel configuration: the modem codecs listed with their drivers; the early patch (the vendor ID of the Si3054) and its module option written for a codec with no driver outside the list of snd-hda-codec-si3054, or for a named codec; refused without the patch loader; a warning for a different `patch=` option; the two files removed |
| `Si3056.*` (`si3056_test.cpp`, label `quick`) | The country settings of the Si3056 datasheet (`si3056.h`): the names, and the registers that they give on a Si3018 and a Si3019 line side, with the other bits kept |
| `Si3054.*` (`si3054_test.cpp`, label `quick`) | The country settings of the Si3054 datasheet (`si3054.h`): the names, the chip ID check, the registers on and off hook, with the other bits kept |

**The Windows driver** (`platforms/windows/winmodem/test/`):

| Test | What it tests |
|---|---|
| `PortTest.*`, `Wire.*` (`port_test.cpp`, label `quick`) | The COM port of the virtual modem driver (`platforms/windows/winmodem/port.h`): reads under each type of serial timeout, writes held and timed, the events of `WaitCommEvent`, the lines of the modem and the DTR and RTS of the application, `LSRMST_INSERT`, purges, the settings; the frames to dmodemd ([windows.md](windows-details.md#the-virtual-modem-driver---driver)) |
| `VirtualModem.*` (`vmodem_test.cpp`, label `quick`, Windows under Wine) | dmodemd.exe on the pipe of the driver (`--driver`), with the end of the driver (port and pipe) in the test: AT commands and the settings of the INF, DSR that follows dmodemd, the driver that comes back, `--driver auto`, a name that is already used; its `bridge` for the `WIN_DRIVER=1` of `frontend/asterisk/test/sip.sh` |
| `umdf1_test` (label `quick`, Windows) | The driver for Windows 7 and 8 (`dmodemvm7.dll`, UMDF 1) in a host of the test, with dmodemd.exe on its pipe |
| `winmodem_inf`, `dmodem_driver_list` (label `quick`) | `dmodem.inf` as `platforms/windows/winmodem/make_inf.py` makes it from the result codes of the core; `dmodem-driver.exe list` (Windows) |

## Test logs

If a ctest run has a failure, it keeps the logs of the failed tests in
a separate directory under `build/test-logs/`. The name of the directory
is the start time of the run (`latest` points to the newest). A run
without a failure does not keep logs there. Skipped tests are not failures.

    build/test-logs/2026-10-16_21-34-03/
        run.txt                     when, the ctest command, the commit, the host
        results.txt                 each test as it ends: PASS, FAIL or SKIP, its exit
                                    status and seconds
        summary.txt                 the counts, then results.txt, failures first
        open.open_v90a_ulaw/        a test that failed (or was skipped, or killed)
            output.log              what it printed (ctest's output of it)
            info.txt                its command, start, debug levels, environment
            result.txt              its line of results.txt
            modemA.log, modemB.log  a call's modem logs (dmodemd_alsa: exchange.log,
                                    dmodemd-<line>.log)
        open.open_v90a_ulaw.2/      the same test again in the run (ctest --repeat)

This operates with plain ctest, also with `-R`, `-L` or `--repeat`. A
fixture does it (`cmake/test_logs.cmake`):

1. `test_logs_begin` makes the directory of the run before the first test.
2. Each test runs under `cmake/test_run.sh`, which keeps its output and
   also gives it to ctest. A test finds its directory in
   `DMODEM_TEST_DIR`.
3. When a test passes, the launcher deletes its directory immediately.
   A test without its `result.txt` was killed (for example at its ctest timeout)
   and counts as failed.
4. `test_logs_end` writes the summary after the last test. If the run
   stopped without a failure, it deletes the directory of the run and
   points `latest` at the newest run that stays.

Settings:

- `DMODEM_TEST_KEEP_PASSED=1` keeps all logs (about 100 MB for a
  full run).
- The 20 latest runs are kept (`-DDMODEM_TEST_LOG_KEEP=<n>`).
- `-DDMODEM_TEST_LOG_ROOT=<dir>` puts them in a different location.

### Debug levels

Each run records much log data. The launcher sets the debug level of
each modem and library that the tests run to `DMODEM_TEST_DEBUG` (5 by
default), where it is not already set:

- `DSP_DEBUG` (the pumps), `CORE_DEBUG`, `DMODEM_DEBUG` (libdmodem),
  `DBG` (the modems of the interop calls), `DMODEMD_DEBUG` (the `-d` of
  dmodemd);
- `LINK_DEBUG` and `SPANDSP_DEBUG` are enabled.

At level 5, the modems log each step of a call, with the values of their
equalizers and retrains. Levels 6 and higher log each bit and symbol
(`DSP_DEBUG=6 ctest -R ...` for one test). `DMODEM_TEST_DEBUG=0` keeps
the levels of the tests themselves. With all of this, a full run takes
about a tenth more time.

The log levels must not change what the modems do. Thus
`pump_test_no_log` runs the V.34, V.32 and V.61 cases of `pump_test`
with `DMODEM_TEST_DEBUG=0`. Do not put an increment or another call that
changes state in the arguments of `DSP_DBG` or `DSP_TRACE`, because they
are evaluated only at a higher level.

`dmodem_bridge_test` does not use `DMODEM_DEBUG`. Its 16 modems at level
5 write more log data than ctest can read, and on macOS the calls then do
not end in time. Use `BRIDGE_DEBUG=<level>` to get its log.

A call that you run manually (`interop_call`, or a test program outside
ctest) writes its modem logs to `LOG_DIR`, or to `build/dsp/test/logs/<test>/`
for the test programs.

## How the calls keep time

The interop calls do not use the wall clock. The time of a call is the
time of its line, and the driver (`interop_call.cpp`) carries the line.

### Flow control of the line (RTS and CTS)

The driver moves the samples itself: from the output of each modem to
the input of the other modem, or through netsim with `NET`. It moves
them in steps of 10 ms of line time. Between the driver and each
program (our modem, a peer, netsim) there is flow control, as RTS and
CTS do it for a serial port (`LINE_FLOW_FD`, a socket;
`frontend/dmodemd/line_flow.h`):

1. The driver writes the samples of one step to the inputs of the two
   modems.
2. The driver sends RTS to each modem. The RTS gives the number of
   samples and the number of DTE octets that the driver has written.
3. Each modem reads all of that and does its work. Then it waits, and
   sends CTS. The CTS gives the number of samples and of DTE octets
   that the modem has written, and the number of DTE octets that it
   has taken.
4. The driver reads exactly those samples and octets.
5. With `NET`, the driver gives the samples of the two modems to
   netsim (those of A first), sends RTS, and reads the output of netsim
   after its CTS.

The driver sends no more of the line before the CTS. Thus:

- **A program cannot run ahead of another program.** The two modems
  and netsim are always at the same time of the line.
- **A command or an octet of data meets the line at the same sample in
  each run.** The driver writes to a DTE only between two steps. The
  kernel passes the octets of a pty on a moment after the write. Thus,
  a modem sends CTS only when it has all the octets that the RTS
  names.
- **A signal to netsim meets the line at the same sample in each run**
  (`NET_SYNC`, `WAV`), and also the hook changes of the modems for
  `NET_RING`.
- **A load on the machine changes only how long a call takes**, not
  what the call does.

The seconds of the call are counted in steps of the line. These are
`STREAM`, `MIDCALL`, `WAIT`, `ANSWER_AFTER`, `HANGUP_WAIT` and the
pauses of a fax call. They also include the time that the driver waits
for the messages of the modems.

The wall clock has two functions only:

- A limit on each CTS (`LINE_STALL=<s>`, 120 s by default). If a
  program does not send CTS in that time, or stops, the call fails with
  "the line stopped".
- `MODEM_REALTIME=1`, which gives each step its time of the wall clock
  (this helps when you listen to a call or compare a failure).

### What the modems do

Each modem keeps time by the samples of its line. The Agere, SM56,
PCTel, HSF and Broadcom harnesses count jiffies and timers in samples.
Our core, under the open pumps or the original library, does this with
`PIPE_SYNC`. With `LINE_FLOW_FD`, our modem (`pipe_modem.cpp`):

- does not pace itself, and does not call a line idle after a time of
  the wall clock;
- accepts the commands of the DTE at the periods of `PIPE_SYNC` only
  (each 0.5 s in a data call). The driver gives the first command
  (`ATZ`) 0.25 s into the line;
- accepts the data of the DTE between two half frames (48 samples), or
  immediately while the line waits for the driver.

The peers (`modem_half.cpp`) serve their DTE each 48 samples of the
line, as before.

Three more things keep a call the same from run to run:

- **The line runs from the start.** The modems write the lead silence
  when they start, not at the first `ATD` or `ATA`.
- **The driver waits 100 ms of the line after a CONNECT before it sends
  data** (`DATA_WAIT`). The SM56 shows CONNECT a little before it accepts
  data, and echoes as a command line all data that comes sooner.
- **The data around the mid-call commands of a call (`MIDCALL`) is kept**:
  before the OK of the escape, and immediately after the CONNECT of `ATO`.

### Fax calls

In a fax call (`interop_call --fax`) the driver does T.30 for the two
machines. The line is at `LINE_RATE` (8000, or 9600 with the original
library). The modems accept the commands of the DTE each 192 samples
(`PIPE_SYNC=192`: 20 ms at 9600 Hz, the frame of the original library).
The V.17 receiver of the original library accepts a short train or not
because of the position of its frames. Thus, our training must start at
the same point of those frames each time.

The driver gives `AT+FRH=3` again immediately after each received frame,
while the other modem still sends (CSI and DIS are two frames). A modem
passes over a frame that comes while it has no `+FRH`. Before the flow
control, the sending modem ran ahead of the receiving modem in the
pipes. Thus the driver had the time to wait for the last result of the
sender first.

### Parallel runs

The calls run at a lower priority (`nice` 10) than the remaining
processes of the machine. None of the calls must run alone, and the
number of jobs (`-j`) does not change a result.

`MODEM_REALTIME=1 ctest ...` runs all calls in real time.

## Tools to try a line by hand

The test programs are in `build/dsp/test/`.

### Drops and slips

- `NET_DROP=<s>:<ms>[:a|b]` makes the line silent at `<s>` seconds for
  `<ms>` milliseconds, as a lost packet does. The drop is in the two
  directions, or only toward modem A (`a`) or modem B (`b`).
- `NET_SLIP=<s>:<samples>[:a|b]` puts in that many samples of silence
  toward modem A (or B), or leaves out samples (a negative count), once.
  A SIP jitter buffer that starts again does this.

### interop_call

The calls go through `interop_call.cpp`. The `interop_call` program
makes one call manually:

    interop_call <caller> <answerer> ["ATX3;AT+MS=122"]
    interop_call --fax <sender> <receiver> [mod] [AT setup]

The settings of the call come from the environment (`interop_call.h`:
`NET`, `STREAM`, `BULK`, `CALLS`, `EXPECT_B`, ...; `NETSIM` for the path
of netsim and `LOG_DIR` for the logs, by default the current directory).

A call connects two modem processes with pipes: `half_open` (this code
on the modem core, `core/`) and the harness of a different modem, or a
second `half_open` (the `open` label). Each goes through the full
controller of the modem: AT commands, V.42/LAPM detection and data in
the two directions. `half_open8` is the open modem at 8000 Hz (the
original library does not operate at 8000 Hz). The other modems, their
harnesses and the results of calls with them are in
[interop-details.md](interop-details.md): the original library of Smart
Link (`half_smartlink`), and the Agere, SM56, PCTel, HSF, Broadcom,
Intel and ESS soft modems. Also the modems of spandsp, the emulated
Courier (`half_courier`), the emulated Courier 3453B
(`half_courier3453b`) and the emulated 3Com TC110 (`half_3com`).

### dsp_loopback

    dsp_loopback <dp> [snr dB] [seconds] [srate] [line gain] [clock ppm]
                 [echo dB] [far echo dB]

`dsp_loopback` runs a caller and an answerer through a simulated line
with delay, a low-pass filter, white noise and an optional sample clock
offset. Then it checks the bit error rate in the two directions. It is
the simulation that `pump_test` uses, to try a line from the command
line.

| Setting | Effect |
|---|---|
| `[echo dB]` | An echo of the signal of each modem (the echo of the hybrid, about 2 ms) at that level |
| `[far echo dB]` | The hybrid echo of the far end, after a round trip over the line |
| `FAR_DELAY=<samples>` | Delays the far echo more, as over VoIP |
| `LINE_DELAY=<samples>[:<samples>]` | More delay toward the answerer (and toward the caller, if a second value is given) |
| `CALLER_DP=<id>` | Gives the caller a different pump from the answerer (automode) |
| `FLAT=1` | Removes the low-pass filter |
| `DUMP=<prefix>` | Records what each side hears |
| `CODEC=amr:12.2` | Puts a speech codec on the line in each direction (at 8000 Hz, where the AMR libraries are installed) |
| `HOLE=<s>:<ms>[:<gain>]` | Makes the input of the answerer silent at `<s>` seconds for `<ms>` milliseconds, as a lost packet does. With `<gain>`, the input goes to that gain and does not become silent (a step in the level). The output also shows the time from the first bit error to the last |

V.34 between two open modems (`dsp_loopback 8 ...`, with the low-pass
filter, no bit errors):

| SNR | Rate |
|---|---|
| 40 dB | 33600 bit/s (also with near and far echo 6 and 10 dB below our signal; with ±80 ppm clock offset, 33600 one way and 31200 the other) |
| 38 dB | 31200 |
| 35 dB | 28800 |
| 33 dB | 26400 |
| 30 dB | 24000 |
| 28 dB | 21600 |
| 25 dB | 19200 |
| 22 dB | 14400 |

With `FAR_DELAY` set to 200 ms, it still runs at 33600 bit/s.

## netsim: the simulated network

`NET=<rate A>:<rate B>:<ulaw|alaw>` puts `netsim`, a simulated G.711
network, between the two modems. Each direction goes through the G.711
law at 8000 Hz. A modem at 9600 Hz connects through a converter that
operates as a codec on an analogue line: a raised cosine at 4000 Hz.
Thus, the PCM samples stay free of intersymbol interference.
`NET_PLAIN=1` uses the short resampler of dsp_util instead, which is not
free of it. Thus, V.90 falls back to V.34 through it.

### Analogue modems at 8000 Hz

`NET_ANALOG=a` (or `b`) with `NET=8000:8000` makes A (or B) an analogue
modem with its codec at 8000 Hz (the raised cosine sampled at
`NET_PHASE`, `NET_PPM`). `MODEM_ANALOG=<name>` (or `1`) gives that
`half_open` an analogue line (`Host::analog_line()`: it dials there, and
its pumps are the pumps of the analogue modem).

### Mobile speech codecs

`NET_CODEC=amr:12.2` or `NET_CODEC=amrwb:23.85` puts the speech codec
of a mobile network on the 8000 Hz line instead of G.711. AMR is 4.75 to
12.2 kbit/s, and AMR-WB is 6.6 to 23.85 kbit/s. Each direction is
encoded and decoded frame by frame (`dsp/test/codec_sim.cpp`, on the
OpenCORE and VisualOn libraries: the libopencore-amrnb-dev,
libopencore-amrwb-dev and libvo-amrwbenc-dev of Debian; without them,
netsim tells this).

- `:dtx` after the rate enables the discontinuous transmission of the
  codecs.
- `NET_CODEC_LOSS=<percent>` erases that percentage of the frames at
  random (`NET_CODEC_SEED`), as lost packets would.
- `codec_probe` runs a file of samples through the same codec, to
  measure its effect on a signal.

The effects of the modulations and the codecs on each other are in
[cellular/](cellular/v_cvm.tex), a proposed Recommendation for data over
the speech paths of mobile telephony ([v_cvm.pdf](specs/v_cvm.pdf)).

### Impairments toward the 9600 Hz modem

- `NET_GAIN` sets an analogue gain on the path to the 9600 Hz modem.
- `NET_PAD=<dB>` puts a digital loss pad on that path: each code is
  encoded again that much lower.
- `NET_RBS=<mask>` adds robbed bit signalling. In the samples whose
  count mod 6 has its bit set in the mask, netsim sets the least
  significant bit of the octet to 1, as on T1 trunks.

The DIL of V.90 finds pads and robbed bits ([v90a.md](dsp/v90a.md)).

The codec of the 9600 Hz modem is on the clock of the network, with its
samples on the symbols of the network, except in these conditions:

- `NET_PHASE=<fraction>`: its samples are that fraction of a network
  sample late; or
- `NET_PPM=<ppm>`: its clock is that many parts per million fast, in the
  two directions.

This models a converter whose output times move with the clock (the
raised cosine of netsim toward the modem, a 3900 Hz low pass from it).
The PCM receiver of V.90 must follow it.

### Echoes

The modem must add its own echo from the hybrid of its line, because
netsim has the samples in blocks:

- `DSP_TEST_ECHO=<dB>:<ms>[a|c]` makes an open modem at 9600 Hz receive
  what it sent `<ms>` before, `<dB>` down, through a high pass at 300 Hz
  and a low pass at 3400 Hz (`a` or `c`: only the answerer or the
  caller).
- `NET_ECHO=<dB>:<ms>` adds the echo of a hybrid at the line of A, in the
  sample clock of A: what A receives comes back with what it sends.
  netsim takes it from the line before the codec of A would clip it.

The `NET_ECHO` delay must be more than the time by which the modem at A
sends ahead of what it has received (about 20 ms for the HSF
modem). If not, netsim tells how many samples went without their echo.
A canceller cannot learn an echo with gaps in it.

`NET_ECHO` is the far echo of the modem at B: the signal of B goes
through the network, comes back from the hybrid of A, and goes through
the network again. `NET_ECHO_B=<dB>:<ms>` adds the same echo at the line
of B, which is the far echo of the modem at A. The two can be set
together. `NET_DELAY=<ms>` adds the delay of the network to each
direction, and thus two times that delay to each far echo.

### Impairments of an analogue network

Old trunks use analogue carrier systems, and the local lines pick up
interference. `line_impair.h` has these impairments, each as a class of
its own. `line_impair_test` tests each class alone with a known signal.

- `NET_FREQ=<Hz>[:<Hz>]` moves the spectrum of the signal by that
  frequency offset, as a carrier system does when its two carriers are
  not equal. The second value is the offset of the direction from B to
  A. If it is not given, the two directions have the same offset.
- `NET_JITTER=<degrees>:<Hz>` moves the phase of the signal as a sine
  wave: `<degrees>` from peak to peak, at `<Hz>`. The hum of the power
  supply in a carrier system causes this, thus 50 Hz or 60 Hz and their
  harmonics are typical.
- `NET_HUM=<rms>[:<Hz>]` adds the hum of the power supply: the frequency
  (60 Hz if not given) with its third harmonic at half the amplitude and
  its fifth harmonic at a quarter of the amplitude. `<rms>` is the level
  of the sum.
- `NET_IMPULSE=<at s>:<peak>[:<ms>[:<every s>]]` adds impulse noise. One
  burst starts at `<at s>`. Its length is `<ms>` (1 ms if not given). If
  `<every s>` is given, a burst comes again after each such interval. A
  burst is an oscillation at 1000 Hz. It starts at `<peak>` and
  decreases to one twentieth of `<peak>` at its end.
- `NET_TONE=<rms>:<Hz>[:<to Hz>[:<at s>[:<for s>]]][,...]` adds single
  tones. Each tone has its level, its frequency, its start time and its
  length. If `<to Hz>` is different from `<Hz>`, the frequency changes at
  a constant rate from `<Hz>` to `<to Hz>` during the length. A tone
  without a length stays for all the call. Use a comma between tones (a
  maximum of 8).
- `NET_PHASE_HIT=<at s>:<degrees>` turns the phase of the carrier system
  by `<degrees>` at that time, in the two directions.
- `NET_LOSS=<dB>` decreases the signal of each direction by that loss
  before the noise is added. The level of the noise does not change, thus
  the signal-to-noise ratio decreases.
- `NET_HUM_DIR`, `NET_IMPULSE_DIR` and `NET_TONE_DIR` set the direction:
  `ab` for the signal from A to B only, `ba` for the signal from B to A
  only.

The levels are in units of a 16-bit sample. A sine wave of 0 dBm0 has
15770 rms, thus -20 dBm0 is 1577 rms and -45 dBm0 is 89 rms. The times
are in seconds of the line. With `NET_SYNC=1`, the times of
`NET_IMPULSE`, `NET_TONE` and `NET_PHASE_HIT` start at CONNECT.

The frequency offset and the phase jitter operate on the linear samples
of the line, before the G.711 law of the network. They make that
direction about 8 ms later (63 samples), because the filter that
makes the analytic signal has this delay. The far echo of a modem goes
through the two directions. Thus, its offset is the sum of the two
offsets, and it is zero only when the two offsets are opposite.

The hum, the impulse noise and the tones come at the same location as
the noise of `NET_NOISE`.

These calls between two open modems go through the impairments
(`open_test`), and the data must come through each:

| Call | Line | Result |
|---|---|---|
| `open_34_freq_offset` | 7 Hz from A to B, -7 Hz from B to A | V.34 at 33600 bit/s, as without the offset. Each modem tells the offset that it measured |
| `open_132_freq_offset` | the same | V.32bis at 14400 bit/s |
| `open_122_freq_offset` | the same | V.22bis at 2400 bit/s. Each modem tells the offset that it took |
| `open_34_jitter`, `open_34_jitter_50` | 10 degrees of jitter at 60 Hz, at 50 Hz | V.34 at 31200 bit/s (16800 to 19200 bit/s before the predictor) |
| `open_34_jitter_100` | 5 degrees at 100 Hz | V.34 at 33600 bit/s |
| `open_132_jitter`, `_50`, `_100` | the same three | V.32bis at 14400 bit/s (12000 bit/s before the predictor) |
| `open_122_jitter`, `_50`, `_100` | the same three | V.22bis at 2400 bit/s |
| `open_34_hum`, `open_34_hum_50` | hum at 100 rms and 60 Hz, at 300 rms and 50 Hz | V.34 at 31200 to 33600 bit/s (24000 bit/s before) |
| `open_34_impulse` | a burst of 2 ms each second, peak 8000 | V.34 stays at 33600 bit/s. V.42 sends the broken frames again |
| `open_34_far_echo` | each far echo 15 dB down, 100 ms each way | each modem finds its far echo and cancels it. V.34 at 24000 to 26400 bit/s |
| `open_34_far_echo_roll` | the same, and 0.1 Hz of offset each way: the phase of the far echo rolls at 0.2 Hz | the canceller measures the roll and follows it. V.34 at 24000 to 26400 bit/s |
| `open_34_far_echo_offset` | the same with 1 Hz each way: a roll of 2 Hz | V.34 at 21600 bit/s (9600 bit/s before, with the canceller off) |
| `open_132_far_echo` | each far echo 15 dB down, 100 ms each way | V.32bis finds its far echo and cancels it (12 dB). 14400 bit/s. Before, the call retrained continuously |

### European lines (ETS 300 114)

ETS 300 114 (edition 2, annex C) of ETSI gives the test lines and the
interference for modems on the European telephone network. These calls
apply its values between two open modems:

| Call | Line | Result |
|---|---|---|
| `open_34_tone_16`, `open_34_tone_100` | a tone of 16 2/3 Hz (railway supply) or 100 Hz at -20 dBm0 during all the call | V.34 at 33600 bit/s |
| `open_<m>_tones` | tones of 16 2/3, 25, 50, 100 and 150 Hz at -20 dBm0, 3 s each, in data mode | V.34 retrains one time and goes back to 33600 bit/s. V.32bis and V.22bis continue |
| `open_<m>_sweep` | a tone at -45 dBm0 that goes from 300 Hz to 3400 Hz | V.34 decreases its rate while the tone is in the band. V.32bis and V.22bis continue |
| `open_<m>_phase_hit` | a phase hit of 30 degrees | V.34 retrains one time and goes back to 33600 bit/s. V.32bis and V.22bis continue |
| `open_<m>_break_5ms` | an interruption of 5 ms | all three continue |
| `open_<m>_etsi_line1` | test line 1 (severe): loss 20 dB, noise 39 dB below our signal, offset 4 Hz, roll of the far echo 0.2 Hz, jitter 5 degrees at 100 Hz, echo at 50 ms. Then a phase hit, impulses and an interruption | V.34 at 12000 to 14400 bit/s, V.32bis at 7200 bit/s, V.22bis at 2400 bit/s |
| `open_<m>_etsi_line2` | test line 2 (average): loss 12 dB, echo at 5 ms. Then impulses, an interruption, the tone that sweeps and the five single tones | V.34 at 24000 bit/s, with retrains during the tones. V.32bis at 14400 bit/s with its far echo canceller. V.22bis at 2400 bit/s |

`<m>` is `34`, `132` or `122`.

The modem has these functions for such lines:

- The call progress detector and the retrain detector of V.34 compare a
  tone with the energy above 200 Hz only. Before, a strong tone of
  16 2/3 Hz hid the answer tone, and the call fell back to V.22bis.
- The line probing and the other receivers of phase 2 of V.34 get their
  samples through a high pass filter at 200 Hz. Before, a tone of 100 Hz
  at -20 dBm0 gave 2400 bit/s on a line that is good for 33600 bit/s.
- The primary channel receiver of V.34 has a high pass filter at 180 Hz.
  `DSP_RXHP=0` removes it (for tests).
- V.32bis has a canceller for the far echo: the echo canceller of V.34
  operates after the near echo canceller of V.32bis. `DSP_V32_FAR=0`
  removes it (for tests).
- If a retrain of V.34 does not complete before its timeout, the modem
  starts a retrain again (a maximum of two times) before it ends the
  call.

These limits are not corrected:

- A tone of 100 Hz or 150 Hz at -20 dBm0 that starts in data mode causes
  one retrain of V.34. With a loss of 12 dB, such a tone is stronger than
  the signal of the remote modem.
- The far echo canceller follows a roll of 2 Hz at most.

`INTEROP_ENV="<name>=<value> ..."` sets more environment for each call of
a test run, after the environment of the call. Use it to try a call on a
different line, for example
`INTEROP_ENV="NET_FREQ=3" ./open_test --gtest_filter=open.open_34_hum`.

## The fax calls and the fax modulation tests

The fax calls (`<label>_fax_*`) operate as the data calls, with
`AT+FCLASS=1`. `interop_call --fax` does the T.30 side of the two fax
machines: CSI/DIS, DCS, TCF, CFR, one page (for V.17, with the short
train), EOP, MCF and DCN, at up to ten times real time (refer to [Fax
calls](#fax-calls)). It accepts a page with a bit error rate below
1e-3, because the original library makes some bit errors with some of
its own signals. A fax page without ECM can accept that rate.

The `Class1/FaxModulation.*` cases of `fax_test` send random data through
each fax modulation over a simulated line:

- The V.17 short train codes run a long train first. Thus, the receiver
  has an equalizer from which to start.
- Some V.17 14400 cases (`_page<seed>`) send the MH bits of a test page
  instead, as do the `_page` cases of `spandsp_test` from the
  transmitter of spandsp.

The series of the same few patterns on a page move the loops of the
receiver in a way that random data does not. Thus, a page can lose a row
where random data goes through. The selected seeds are pages that lose a
row with a faster AGC and timing loop in the receiver.
