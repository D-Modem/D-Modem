# The CPU benchmark

`dmodem_bench` measures the CPU time of libdmodem. It connects two
modems (or two fax machines) back to back in one thread. Each case makes
one call for a fixed line time. The two modems send data that does not
compress in the two directions.

The benchmark also calculates a fingerprint of each case. The
fingerprint is a hash of all the samples that the two modems send and of
all the data that they receive. If a change does not change the
fingerprints, the output of the modem is bit-exact.

## How to run the benchmark

1. Configure a release build with the tests:

   ```sh
   cmake -B build -DDMODEM_TESTS=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
   ```

2. Run the benchmark target:

   ```sh
   cmake --build build --target bench
   ```

   The target runs each case three times and shows the fastest run.

3. To run some cases only, run the program directly:

   ```sh
   build/dsp/test/dmodem_bench -r 5 v92 v34
   ```

## Options

| Option | Function |
|---|---|
| `-s <seconds>` | The line time of each case. The default is the line time of the case. |
| `-r <repeats>` | Run each case this number of times. The output shows the fastest run. |
| `-p` | Under Callgrind: write the profile of the handshake to a file of its own. |
| `-M` | Use the rate matrix in place of the standard cases. |
| `-n <dBm0>` | Add white noise at this level to the line of each data call, in place of the noise of the case. |
| `-S <seed>` | The seed of the line noise. Use different seeds to make a set of calls with different noise. |
| `-l` | Show the cases, then stop. |
| `<case> ...` | The names of the cases to run. The default is all the cases of the set. |

## The cases

| Case | Line time | Call |
|---|---|---|
| `v92` | 60 s | V.92. The caller is the analogue modem (`S117=2`). The answerer is the digital modem (`S117=1`). G.711 network. |
| `v90` | 60 s | V.90. The same ends as `v92`. |
| `v91` | 60 s | V.91 between two digital modems. G.711 network. |
| `v34` | 60 s | V.34 at 33600 bit/s. Linear samples. |
| `v32bis` | 60 s | V.32bis at 14400 bit/s. Linear samples. |
| `v22bis` | 60 s | V.22bis at 2400 bit/s. Linear samples. |
| `fax_v17` | 120 s at most | A fax of two pages with V.17. G.711 network. |
| `fax_v29` | 120 s at most | A fax of two pages with V.29. G.711 network. |
| `varc_g711` | 60 s | V.ARC/G.711 between two digital modems. G.711 network. |
| `varc_dmt48` | 60 s | V.ARC/DMT on a leased line at 48000 Hz (`AT&L1`). Linear samples. |
| `varc_qam48` | 60 s | V.ARC/QAM on a leased line at 48000 Hz, with the low-density code. Linear samples. |
| `varc_pcm48` | 60 s | V.ARC/PCM as a waveform on a leased line at 48000 Hz. Linear samples. |

A case at 48000 Hz gives the modems frames of 20 ms (960 samples). It
keeps 6 times more data in flight (24 kB each way).

## The rate matrix

The `-M` option selects a matrix of 32 calls. Each modulation runs at each of its rates:

| Cases | Calls |
|---|---|
| `v92_clean`, `v92_n70` ... `v92_n45` | V.92 with no line noise, and with white noise at -70, -60, -50 and -45 dBm0. |
| `v90_clean` ... `v90_n45` | V.90 with the same noise levels. |
| `v34_33600` ... `v34_2400` | V.34 with `+MS` maximum rates from 33600 to 2400 bit/s. |
| `v32b_14400` ... `v32b_4800` | V.32bis with `+MS` maximum rates from 14400 to 4800 bit/s. |
| `v22b_2400`, `v22_1200`, `b212_1200`, `v21_300`, `b103_300` | V.22bis, V.22, Bell 212A, V.21 and Bell 103. |
| `fax_v17_14400` ... `fax_v27_2400` | Fax with V.17, V.29 and V.27ter, each at two rates. |

`+MS` does not set a maximum for the PCM downstream rate. Thus the V.92 and V.90 cases add noise to the line, and the modems select lower rates, as on a real line. The noise comes from a fixed seed, thus each run is the same.

## The output

The program writes one line for each case and a total line:

| Column | Meaning |
|---|---|
| `line_s` | The line time of the call, in seconds. |
| `cpu_s` | The CPU time of the call, in seconds. |
| `x_real` | The line time divided by the CPU time. This value is the number of calls that one CPU core can do in real time. |
| `ms_per_s` | The CPU time, in milliseconds, for each second of line time. |
| `hs_s` | The line time of the handshake, in seconds: from the dial to the time that the two modems are online. |
| `hs_ms`, `dat_ms` | The CPU time, in milliseconds, for each second of the handshake and of the data mode. |
| `max_ms`, `max_s` | The CPU time, in milliseconds, of the slowest frame of 20 ms of one modem, and the line time of that frame, in seconds. Refer to [The slowest frame](#the-slowest-frame). |
| `rate` | The transmit and receive rates of the caller, in bit/s. |
| `rx_a`, `rx_b` | The bytes that the caller and the answerer received. For a fax, `rx_b` is the number of pages that the receiver received. |
| `fingerprint` | The hash of the samples and of the received data. |

The exit status is 1 if a case did not connect or if data was wrong.

## How to compare two builds

1. Build the two versions in two build folders.
2. Run the same cases in the two builds.
3. Compare the fingerprints. If a fingerprint changed, the output of that
   case is not bit-exact.
4. Compare the `cpu_s` column.

A change that is not bit-exact can change the fingerprints. Then compare
the bit error performance:

1. Run the same calls with line noise and different seeds in the two
   builds. For example:

   ```sh
   for s in 1 2 3 4 5 6; do build/dsp/test/dmodem_bench -s 30 -n -48 -S $s v34; done
   ```

2. Compare the `rate`, `rx_a` and `rx_b` columns. The error correction
   sends frames with errors again, thus more bit errors give fewer
   received bytes.

The CPU time changes from run to run. Use `-r 5` or more on a machine
that does no other work. For a measurement that does not change, count
the instructions with Callgrind:

```sh
valgrind --tool=callgrind build/dsp/test/dmodem_bench -s 30 v92
callgrind_annotate callgrind.out.<pid> | head -40
```

To see the hot spots of the handshake alone, add `-p`. Then the call writes the profile of its handshake to a file that ends in `.1`. To get the hot spots of the data mode, subtract each function's cost in the `.1` file from its cost in a profile of the whole call (a run without `-p`).

## The slowest frame

The audio callback gives the modem one frame of 20 ms. If the modem
uses more than 20 ms of CPU time for one frame, the sound card or the
network loses samples (issue 388). A slow CPU, for example a Raspberry
Pi, is about four times slower than the build machine. Thus, keep
`max_ms` below 5 ms.

Usually the slowest frame is at the start of a call. A calculation that
occurs one time, for example the fit of an echo canceller, then uses all
of its CPU time in one frame. Divide such a calculation into parts, and
do one part in each frame. If `max_s` shows a time in the data mode,
find the frame with Callgrind.

This table gives `max_ms` on the build machine before and after the
changes for issue 388. The output of each case is bit-exact, but for
`varc_qam48`:

| Case | Before | After | The change |
|---|---|---|---|
| `v90` | 4.0 ms | 1.4 ms | The V.34 echo canceller adds the sums of its least squares fit as the samples arrive. |
| `v92` | 2.7 ms | 1.8 ms | The same. |
| `varc_dmt48` | 4.3 ms | 2.2 ms | The FFT does two butterflies at a time. The clock loops share one table. |
| `varc_pcm48` | 4.6 ms | 2.5 ms | The same. |
| `varc_qam48` | 10.8 ms | 4.4 ms | The receiver decodes the low-density code in steps over the samples. |

The fax cases have a slowest frame of about 33 ms at the end of a page.
The T.30 engine codes and decodes a full page (JBIG and T.4) in one
frame.

## The benchmark of the V.92 prefilter design

`v92_pf_bench` measures only the prefilter design of the V.92 digital
modem (issue 388). It does not make a call. It makes TRN2u on simulated
lines (low pass, high pass and noise) and runs the design on each line.

```sh
build/dsp/test/v92_pf_bench            # the fixed lines, A-law
build/dsp/test/v92_pf_bench -u -x 200  # µ-law, and 200 random lines
```

The columns are: the time of the channel fit, of the prefilter and of
all of the design, the number of parts and the time of the longest part,
the rate, the delay, the fingerprint of the result and the fingerprint
of the CPd alone. To compare two builds, compare the last column. If
the CPd fingerprint of each line is the same, the analogue modem gets
the same CPd.
