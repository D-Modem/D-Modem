# Tests against a physical modem: technical details

This page gives the details of the hardware test harness in
`tools/hwtest/`. For the setup and the procedure, refer to
[Tests against a physical modem](hwtest.md).

## The files

| File | What it contains |
|---|---|
| `modemlink.py` | The serial ports, the AT dialogue, the test data stream and the parser of the CONNECT reports. `hwtest.py` and `modem-agent.py` both use it. |
| `modem-agent.py` | The agent. It runs on the machine of the physical modem. |
| `hwtest.py` | The runner. It runs on the machine of dmodemd. |
| `profiles.json` | The AT commands of each type of modem. |
| `matrix.json` | The default test cases. |
| `test_hwtest.py` | The unit tests, with two fake modems. ctest runs them (`hwtest_harness`, label `quick`). |

`modemlink.py` and `modem-agent.py` use only the standard library of
Python. They run on Python 3.4 and later. Thus they run on Windows XP.
`hwtest.py` needs Python 3.5 or later.

## Ports

A port is a text. A suffix `,<baud>` sets the speed. The default speed
is 115200.

| Text | Port | How it opens |
|---|---|---|
| `/dev/ttyUSB0`, `/dev/ttyDM0` | A POSIX serial device or a pty | `termios`: raw mode, 8N1, RTS/CTS if the device has it |
| `COM3`, `COM12,57600` | A Windows COM port | The Win32 API through `ctypes`: 8N1, RTS/CTS, DTR on |
| `tcp://host:port` | A raw TCP socket | A serial server, or the fake modem of the unit tests |

On a POSIX port and on a COM port, the hangup can drop DTR. A pty and a
TCP port have no DTR.

## The AT dialogue

The runner sends each command with a CR. It reads lines until one of
these final results comes: `OK`, `ERROR`, `NO CARRIER`, `BUSY`,
`NO DIALTONE`, `NO DIAL TONE`, `NO ANSWER`, `DELAYED`, `BLACKLISTED` or
`+CME ERROR`. A dial or an answer also stops at `CONNECT`. The runner
ignores the echo of the command.

The answer step waits for `RING`. Then it sends the answer command of the
profile (`ATA`).

The hangup step waits for the guard time (1.2 s), sends `+++`, and waits
for `OK`. If no `OK` comes, it drops DTR for 1 s. Then it sends `ATH0`.

### The CONNECT reports

`parse_connect()` reads these lines into the result of each end:

| Line | Key |
|---|---|
| `+MCR: <mod>` | `modulation` |
| `+MRR: <rate>` | `rx_rate` |
| `+ER: <protocol>` | `protocol` |
| `+DR: <compression>` | `compression` |
| `CARRIER <rate>` (Rockwell) | `carrier` |
| `PROTOCOL: <text>` (Rockwell) | `protocol` |
| `COMPRESSION: <text>` (Rockwell) | `compression` |
| `CONNECT <rate>[/<text>]` | `connect`, `connect_rate` |

The profiles enable `+MR=1`, `+ER=1` and `+DR=1`. Thus, each modem that
has V.250 reports gives its modulation.

## The test data

The two ends make the same stream of bytes from a seed. The stream
generator is xorshift32. Each value selects one of 62 letters and
digits. Thus, the stream has no flow control character (XON, XOFF), no
`+` and no CR or LF.

The receiver compares each byte with the stream. It counts the bytes
that are different. It stops when all the bytes arrived, at the timeout,
or after `--idle` seconds with no byte. Before the first byte, it
ignores CR and LF, because the LF of the CONNECT line can come after
`CONNECT`.

The timeout is `bytes × 10 / rate × 2 + 30` seconds. `rate` is the lowest
`CONNECT` rate of the two ends, or 2400 if no end gave a rate.

The `bit/s` value in the summary is the rate of the data at the DTE:
the bytes × 8, divided by the time from the first byte to the last byte.
With V.42bis or MNP 5, this rate can be more than the line rate, because
the stream is compressible (62 symbols in 8 bits).

## The agent protocol

The connection is TCP. Each request and each reply is one JSON object on
one line, with a LF at the end. The agent serves one client at a time,
and obeys one request at a time.

Each request has `op` and, optionally, `id`. The reply has the same `id`
and `ok`. If `ok` is `false`, the reply has `error` (a text).

| `op` | Arguments | Reply |
|---|---|---|
| `hello` | `token` | `agent`, `version`, `port`, `platform`, `python` |
| `at` | `cmd`, `timeout` (s, default 5) | `final`, `lines` |
| `dial` | `cmd` (the full command, for example `ATDT100`), `timeout` | `final`, `lines`, `info` |
| `answer` | `timeout`, `cmd` (default `ATA`) | `final` (`NO RING` if no RING came), `lines`, `info` |
| `hangup` | `guard` (s, default 1.2) | `final` (the result of `ATH0`) |
| `send` | `seed`, `count` | `seconds` |
| `recv` | `seed`, `count`, `timeout`, `idle` | `received`, `errors`, `first_error`, `seconds`, `status` |
| `flush` | | (nothing) |
| `transcript` | | `lines` (the transcript since the last `transcript` request) |
| `close` | | (nothing). The agent closes the port. The next request opens it again. |

`info` is the result of `parse_connect()`. `status` is `ok`, `timeout`,
`idle` or `no carrier`.

If `--token` is set, the first request must be `hello` with the same
token. The agent refuses all other requests before it. The token is not
encrypted. Use the agent only on a trusted LAN, or through an SSH tunnel
(`ssh -L 7356:127.0.0.1:7356 pc2`).

If an I/O error occurs on the port, the agent closes the port. The next
request opens it again. Thus, the agent continues after a USB modem was
disconnected and connected again.

Example:

```
> {"op": "hello", "token": "abc", "id": 1}
< {"agent": "d-modem-hwtest", "version": 1, "port": "COM3", "platform": "win32", "python": "3.4.4", "id": 1, "ok": true}
> {"op": "at", "cmd": "ATI3", "id": 2}
< {"final": "OK", "lines": ["SupraMax 56K USB"], "id": 2, "ok": true}
```

## Profiles

`profiles.json` has one object for each type of modem:

| Key | What it contains |
|---|---|
| `description` | A text for people. |
| `init` | The commands for each case, before the commands of the mode. |
| `modes` | One list of commands for each mode. If a mode is not in the list, the cases of that mode are skipped. |
| `dial` | The start of the dial command. The runner adds the number. |
| `answer` | The answer command. |
| `probe` | The commands of `--probe`. |
| `diag` | The commands after each call, for the call statistics. |

The profiles are:

| Profile | For |
|---|---|
| `dmodem` | dmodemd, as the digital end (`S117=1`) in the 56k modes |
| `dmodem-client` | A second dmodemd that stands in for the physical modem. It is the analogue end (`S117=2`) in the 56k modes. |
| `conexant-hcf` | Conexant (Rockwell) HCF and HSF modems, for example the Diamond SupraMax 56K USB |
| `generic-v250` | A modem with the V.250 commands. Use it as the start of a new profile. |

## The test matrix

`matrix.json` has a list `cases`. Each case has these keys:

| Key | What it contains |
|---|---|
| `name` | The name of the case. `--case` selects cases by this name. |
| `mode` | The key in `modes` of the two profiles. |
| `caller` | `hw` (the physical modem dials) or `dmodem` (D-Modem dials). |
| `expect.modulation` | The `+MCR` values that pass. If no end gives `+MCR`, the runner does not examine the modulation. |
| `expect.min_rate` | Optional. The lowest `CONNECT` rate of D-Modem that passes. |
| `bytes` | Optional. The test data in each direction. It replaces `--bytes`. |
| `dmodem_extra`, `hw_extra` | Optional. More commands for D-Modem or the physical modem, after the commands of the mode. For example, `["AT\\N0"]` for no error correction. |

## The steps of one case

1. Flush the two ports. Send `AT` to the two modems. If a modem does not
   give `OK`, stop its call. (A modem can stay in a call after an earlier
   run stopped.)
2. Send `init`, the commands of the mode and the extra commands to the
   two modems. A command that does not give `OK` goes into
   `setup_errors`. The case continues.
3. Start the answer step on the called modem.
4. After 0.5 s, send the dial command on the modem that calls.
5. If the two modems send `CONNECT`, send the test data from D-Modem to
   the physical modem. Then send the test data from the physical modem to
   D-Modem.
6. Stop the call on D-Modem, then on the physical modem.
7. Send the `diag` commands to the two modems.
8. Wait for `--pause` seconds.

## The output folder

| File | What it contains |
|---|---|
| `results.json` | `meta` and one object for each run. The runner writes it again after each run. |
| `summary.md` | A table of all the runs. |
| `<case>-<run>.log` | The transcript of the two modems: each line has the time (s), the end, and `<` (to the modem), `>` (from the modem) or `#` (a note). |
| `probe.json` | The answers of `--probe`. |

Each object in `results` has these keys:

| Key | What it contains |
|---|---|
| `case`, `run`, `mode`, `caller`, `start` | The case. |
| `verdict` | `pass`, `fail`, `skipped` or `error` (an exception, for example a lost agent connection). |
| `reason` | Why the case did not pass. |
| `dmodem`, `hw` | `final` (the CONNECT line or the failure) and `info` (from `parse_connect()`). |
| `connect_seconds` | The time from the dial command to the two `CONNECT` lines. |
| `dm_to_hw`, `hw_to_dm` | The result of `recv`, with `bps` and `ok`. |
| `hangup` | The result of `ATH0` on each end. |
| `diag` | The answers to the `diag` commands of each end. |
| `setup_errors` | The commands that did not give `OK`. |

## Result of the harness test

On 2026-12-01, the harness ran the default matrix with two dmodemd
programs on SIP on one machine (the `dmodem-client` profile, 20000 bytes
in each direction). All the cases passed:

| Case | Modulation | CONNECT (D-Modem, the server) |
|---|---|---|
| `v92-hw-calls`, `v92-dm-calls` | V92 | 41333 (the upstream rate) |
| `v90-hw-calls`, `v90-dm-calls` | V90 | 33600 |
| `k56flex-hw-calls` | K56 | 31200 |
| `k56flex-dm-calls` | K56 | 56000 |
| `v34-hw-calls`, `v34-dm-calls` | V34 | 33600 |
| `v32bis-hw-calls`, `v32bis-dm-calls` | V32B | 14400 |
| `v22bis-hw-calls`, `v22bis-dm-calls` | V22B | 2400 |
| `v21-hw-calls`, `v21-dm-calls` | V21 | 300 |
