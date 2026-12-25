# Line equipment quirks: technical details

This page tells how the quirks operate in the code, and how to add a
quirk. For the use of the quirks, refer to [Line equipment
quirks](quirks.md).

## The parts

| Part | File | Function |
|---|---|---|
| `MODEM_QUIRK_*` | `dsp/modem_defs.h` | One bit for each quirk. |
| `MDMPRM_QUIRKS` | `dsp/modem_param.h` | The parameter that a data pump reads with `modem_get_param()`. A core with no quirks gives -1. |
| `+QRK` | `core/at.cpp` (`kept_params`) | The AT command. Its value is the set of bits. |
| `quirks::TABLE` | `core/quirks.cpp` | The name of each quirk, for `DMODEM_QUIRKS`. |
| `quirks::from_env()` | `core/quirks.cpp` | Reads `DMODEM_QUIRKS`. `Modem::kept_init()` calls it at the start, at `ATZ` and at `AT&F`. |

`DMODEM_QUIRKS` accepts names (any case) or numbers. A comma, a space
or a `+` separates them, for example `DMODEM_QUIRKS=fritzbox` or
`DMODEM_QUIRKS=1`. The core logs a word that is not a quirk, and does
not use it.

`AT+QRK` accepts the same names, with a comma between them, for
example `AT+QRK=fritzbox`. A name that is not a quirk gives `ERROR`,
and the value does not change. `AT+QRK?` gives the value as a number.

`AT+QRK` changes the value after the start. Thus `AT+QRK=0` sets a
quirk off that `DMODEM_QUIRKS` set.

## The quirks

### `fritzbox` (bit 0)

The AVM FRITZ!Box replaces ANSam from 2094 Hz to 2106 Hz with a plain
2100 Hz tone, on calls between an analogue or ISDN port and VoIP. The
V.34 pump (`ansam_hz()` in `dsp/dp_v34.cpp`) then sends ANSam at
2090 Hz. For the measurements, refer to "ANSam at a different
frequency" in [V.8 and V.34: technical details](dsp/v34-details.md).

## How to add a quirk

1. Add a bit to `enum MODEM_QUIRK` in `dsp/modem_defs.h`, and add it
   to `MODEM_QUIRK_ALL`.
2. Add its name to `quirks::TABLE` in `core/quirks.cpp`.
3. Change the range of `+QRK` in `kept_params` (`core/at.cpp`), for
   example `(0-3)`.
4. In the data pump, read `modem_get_param(m, MDMPRM_QUIRKS)`. A
   value below 0 is "no quirks".
5. Add a test with the `quirks` of `LoopbackConfig`
   (`dsp/test/loopback.h`), and update `Core.Quirks`.
6. Add a row to the table of [Line equipment quirks](quirks.md), and
   to the `+QRK` command in `docs/at/at_commands.tex`.

## Tests

- `Core.Quirks` (core_test): `+QRK` with numbers and names, `+QRK?`,
  `+QRK=?`, a value or a name that is not a quirk, `AT&F`, `DMODEM_QUIRKS` and `quirks::parse()`.
- `V8Ansam.Frequency` (pump_test): the frequency of ANSam with and
  without the `fritzbox` quirk.
