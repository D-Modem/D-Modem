# Link time and profile guided optimization

Two CMake options make the compiler optimize all of libdmodem as one
program. They do not change the output of the modem. The benchmark
fingerprints stay the same (refer to [benchmark.md](benchmark.md)).

| Option | Values | Default |
|---|---|---|
| `DMODEM_LTO` | `ON`, `OFF` | `ON` with GCC in a `Release` or `MinSizeRel` build. `OFF` in all other builds. |
| `DMODEM_PGO` | `off`, `generate`, `use` | `off` |
| `DMODEM_PGO_DIR` | a directory | `<build>/pgo` |

## Results

The table shows the CPU time of all 12 standard cases of `dmodem_bench`
(840 s of line time), the fastest of 5 runs, on x86-64 Linux.

| Build | CPU time |
|---|---|
| Clang 18, `-O2` | 18.43 s |
| Clang 18, `-O2` with LTO | 18.74 s |
| GCC 13, `-O2` | 23.93 s |
| GCC 13, `-O2` with LTO | 19.85 s |
| GCC 13, `-O2` with LTO and PGO | 18.28 s |

LTO decreases the CPU time of a GCC build by 17%. LTO and PGO together
decrease it by 24%. LTO does not decrease the CPU time of a Clang build.
Thus the default is `OFF` with Clang.

LTO is `OFF` in a debug or `RelWithDebInfo` build because each test
program link optimizes all of the library again. This makes the build
slow.

## How to make a PGO build

Do all the steps in the same build directory. The test programs must be
part of the build (`DMODEM_TESTS=ON`).

1. Configure the build to write a profile:

   ```sh
   cmake -B build -DCMAKE_BUILD_TYPE=Release -DDMODEM_PGO=generate
   cmake --build build
   ```

2. Run the training set. The `pgo-train` target runs `dmodem_bench -M`
   and the four V.ARC cases. With Clang, it also merges the profile into
   `DMODEM_PGO_DIR/default.profdata`. Clang needs `llvm-profdata`.

   ```sh
   cmake --build build --target pgo-train
   ```

3. Configure the build to use the profile, then build again:

   ```sh
   cmake -B build -DDMODEM_PGO=use
   cmake --build build
   ```

Do not use PGO with a cross build or with MSVC. CMake stops with an error
if the compiler is not GCC or Clang.
