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
| `-l` | Show the cases, then stop. |
| `<case> ...` | The names of the cases to run. The default is all the cases. |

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

## The output

The program writes one line for each case and a total line:

| Column | Meaning |
|---|---|
| `line_s` | The line time of the call, in seconds. |
| `cpu_s` | The CPU time of the call, in seconds. |
| `x_real` | The line time divided by the CPU time. This value is the number of calls that one CPU core can do in real time. |
| `ms_per_s` | The CPU time, in milliseconds, for each second of line time. |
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

The CPU time changes from run to run. Use `-r 5` or more on a machine
that does no other work. For a measurement that does not change, count
the instructions with Callgrind:

```sh
valgrind --tool=callgrind build/dsp/test/dmodem_bench -s 30 v92
callgrind_annotate callgrind.out.<pid> | head -40
```
