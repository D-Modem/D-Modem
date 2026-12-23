# The debug line

The debug line is a number that a modem can call to see the statistics
of its connection to D-Modem while the call continues. It shows the line
codec, the modulation, the rates, the signal-to-noise ratio (SNR), the
levels, the echoes, the retrains, the symbols and the errors of the link.
The caller can also start a retrain, change the rate, add noise to the
line, and select a modulation for the next call.

A second number speaks a report of the last modem call of the caller,
also when that call failed.

The debug line uses a diagnostic build of D-Modem. The diagnostic build
is a separate target. The default build does not make it. You can load
the diagnostic engine together with the usual engine and compare them.

## Contents

- [The parts](#the-parts)
- [Build and install](#build-and-install)
- [The dialplan (Asterisk and FreePBX)](#the-dialplan-asterisk-and-freepbx)
- [The FreePBX module](#the-freepbx-module)
- [The screens](#the-screens)
- [The keys](#the-keys)
- [The spoken report](#the-spoken-report)
- [The STATS items](#the-stats-items)
- [The control commands](#the-control-commands)
- [Variables](#variables)
- [The saved records](#the-saved-records)
- [Limits](#limits)
- [Tests](#tests)

## The parts

| Part | Target or file | Function |
|---|---|---|
| Diagnostic core | `dmodem_core_diag` (object library) | The modem core with `DMODEM_DIAG`. It keeps the snapshot of the call, the modulations that it tried, the peak level before the connection, and the rate limit. |
| Diagnostic library | `dmodem_diag` (static library) | `libdmodem` with `dmodem_stats()`, `dmodem_retrain()`, `dmodem_rate_limit()` and `dmodem_set_noise()`. |
| Asterisk module | `app_dmodem_diag` | `app_dmodem_diag.so`. It registers the application `DModemDiag()` only. It loads together with `app_dmodem.so`. |
| ARI program | `dmodem-ari-diag` | `dmodem-ari` on the diagnostic library. Run it with `-a dmodem-diag`, together with `dmodem-ari`. |
| D-PBX worker | `dmodem-dpbx-diag` | `dmodem-dpbx` on the diagnostic library, for the application `diag` of D-PBX. Run it together with `dmodem-dpbx`. Refer to [dmodem-dpbx](dpbx.md#the-debug-line). |
| FreeSWITCH module | `mod_dmodem_diag` | `mod_dmodem_diag.so`. It registers the application `dmodem_diag` only. It loads together with `mod_dmodem.so`. |
| Program on the call | `tools/dmodem-diag` | The screens, the keys, and the spoken report. It is a Go program. |
| Dialplan | `frontend/freepbx/testlines/dmodem-debugline.conf` | The numbers 9920, 9921 and 9922, and the hangup handler that saves the result of each call. |
| Profiles | `frontend/freepbx/testlines/dmodem-debugline.dmodem.conf` | The profiles `diag-full` and `diag-slow` for `dmodem.conf`. |

## Build and install

The diagnostic targets are not in `all`. Build them by name:

```
cmake -B build -DDMODEM_APP_DMODEM=ON
cmake --build build --target app_dmodem_diag dmodem-ari-diag
sudo cmake --install build --component app_dmodem_diag
sudo cmake --install build --component dmodem-ari-diag
```

You need only one of the two engines: `app_dmodem_diag` for `DModem()`
calls, `dmodem-ari-diag` for `dmodem-ari` calls.

For FreeSWITCH, build and install `mod_dmodem_diag`:

```
cmake --build build --target mod_dmodem_diag
sudo cmake --install build --component mod_dmodem_diag
fs_cli -x "load mod_dmodem_diag"
```

Load the Asterisk module:

```
asterisk -rx "module load app_dmodem_diag.so"
```

Start the ARI program with its own Stasis application name. It reads the
same `dmodem.conf` as `dmodem-ari`:

```
dmodem-ari-diag -a dmodem-diag
```

Build and install the program on the call. It needs Go 1.22 or later:

```
cd tools/dmodem-diag
go build -o dmodem-diag .
sudo install -m 755 dmodem-diag /usr/local/bin/
```

The program writes two folders. Make them, and give them to the user of
Asterisk:

```
sudo install -d -o asterisk -g asterisk /var/lib/dmodem-diag/next /var/log/dmodem-diag
```

For the spoken report, install `flite`:

```
sudo apt install flite
```

## The dialplan (Asterisk and FreePBX)

1. Install the dialplan:

       sudo cmake --install build --component freepbx-debugline

   This puts `dmodem-debugline.conf` in `/etc/asterisk`.

2. Add these lines to `/etc/asterisk/extensions_custom.conf`. If
   `[from-internal-custom]` is already in the file, add only the
   `include` line below it.

       #include dmodem-debugline.conf

       [from-internal-custom]
       include => dmodem-debugline

3. Add the profiles of `dmodem-debugline.dmodem.conf` to
   `/etc/asterisk/dmodem.conf`. With the FreePBX module, make the same
   profiles in **Applications > D-Modem** instead (refer to
   [The FreePBX module](#the-freepbx-module)).

4. With `dmodem-ari-diag`, set `DMDIAG_ARI=1` in `[globals]`.

5. Load the dialplan:

       sudo fwconsole reload

The numbers:

| Number | Function |
|---|---|
| 9920 | The debug line. The screen agrees with the rate: Turbo Vision at 9600 bit/s and higher, the plain ANSI screen at 2400 bit/s and higher, the text screen at lower rates. |
| 9921 | The debug line with the text screen at all rates. |
| 9922 | The spoken report of the last modem call of the caller. |

To change the numbers, edit the `[dmodem-debugline]` context.

The hangup handler `dmodem-debugline-save` saves the result of each call
to `DModemDiag()`. To save the calls of a different context also, push
the handler before `DModem()` or `DModemDiag()`:

```
same => n,Set(CHANNEL(hangup_handler_push)=dmodem-debugline-save,s,1)
```

`DModem()` of `app_dmodem.so` sets no `DMODEMSTATS`. Then the record has
the status of the call only.

## The FreePBX module

A profile of the FreePBX module has the checkbox **Diagnostics**. When
it is set, the destination of the profile does these steps:

1. It finds the keys of the caller: the caller ID and the IP address.
2. It reads the modulation that the caller selected for this call (key
   **M**), and deletes it.
3. It pushes the hangup handler that saves the result of the call.
4. It runs `DModemDiag(<profile>)`. With the ARI engine, it runs
   `Stasis(<diagnostic app>,<profile>)`.

The setting **Diagnostic Stasis app** (default `dmodem-diag`) is the
name that `dmodem-ari-diag` registers with `-a`. It must be different
from the **Stasis app**.

To make a debug line with the module:

1. Add a profile. Set **Data goes to** to **A program on a pty**.
2. Set **Command** to
   `exec /usr/local/bin/dmodem-diag -mode auto -log /var/log/dmodem-diag/calls.log`.
3. Clear **Take fax calls**. Set **Diagnostics**.
4. Send an inbound route or a Misc Application to the profile.

The module saves the records with the same keys as
`dmodem-debugline.conf`. Thus 9922 speaks the report of a call to a
profile of the module also.

## The screens

`dmodem-diag` selects the screen with `-mode`:

| Mode | Screen | Use it for |
|---|---|---|
| `tv` | Turbo Vision style: a menu bar with the date and time, four windows, a bar for the SNR, dialogs with shadows, colours. | 9600 bit/s and higher. |
| `full` | A plain ANSI screen with labels and values. | 2400 bit/s and higher. |
| `slow` | Lines of text. It sends a line only when the caller asks for it. | 300 and 1200 bit/s, and terminals with no ANSI. |
| `auto` | `tv` at 9600 bit/s and higher, `full` at 2400 bit/s and higher, else `slow`. | The default. |

The `tv` and `full` screens do not send the full screen again for each
update. `tv` keeps a copy of the screen of the caller, cell by cell. For
each update, it sends only the cells that changed. The first screen is
approximately 4.8 KB. Each update after it is approximately 140 bytes.
`full` sends only the values that changed.

`-charset` sets the box characters of `tv`: `cp437` (the default, for a
DOS or BBS terminal), `utf8` or `ascii`.

All screens show the date and time, the caller ID number and name, the
address of the caller, the dialled number and the codec of the line.

Other options:

| Option | Function |
|---|---|
| `-interval S` | The seconds between two updates. The default is 1 s at 9600 bit/s and higher, 2 s at 4800 bit/s and higher, and 3 s at lower rates. |
| `-idle S` | The seconds with no key before the program ends the call. The default is 900. |
| `-log FILE` | Add one line for each call to `FILE`: the time, the caller, and the last `STATS` line. |

## The keys

The keys are the same on all screens. Upper case and lower case are the
same.

| Key | Function |
|---|---|
| R | Retrain. The modems train again with the same modulation. |
| N | Renegotiate the rate. |
| P | Set the highest rate (2400 to 56000 bit/s). The modem renegotiates to the highest rate of the modulation that is not more than this rate. |
| Z | Add noise to the line. Select the level (off, or -60 to -20 dBm0), then the direction: to the modem of the caller, to D-Modem, or both. |
| M | Select a modulation for the next call from this caller: V.92, V.90, V.34, V.32bis, V.22bis, V.22, V.23, V.21, Bell 212A or Bell 103. Hang up and call again. |
| T | Downstream test. The program sends approximately 8 s of random text. Then it shows the rate. |
| U | Upstream test. Send data to the line. The test ends after 3 s with no data. Then it shows the rate. |
| L | Send the full screen again (`tv` and `full`). Ctrl+L also does this. |
| Q | End the call. |

The `slow` screen has these keys also:

| Key | Function |
|---|---|
| S | One summary line. |
| D | All details, one on each line. |
| W | Watch: one summary line at each interval, until you push a key. |

The noise is white Gaussian noise. The engine adds it to the samples
before the receiver (from the caller) and after the transmitter (to the
caller). The level is the level of the noise in dBm0.

## The spoken report

`dmodem-diag -speak "<record>" -out <file.wav>` makes a spoken report of
a saved record. It runs `flite`, then changes the WAV file to 8000 Hz
mono for Asterisk. `-tts` sets a different text-to-speech command, with
`{text}` and `{out}` in it. `-text` writes the report as text, with no
WAV file.

The report tells:

- For a connection: the modulation, the rates, the error correction and
  the compression, the time online, the SNR, the retrains and
  renegotiations, the frame errors, and how the call ended.
- For a call that failed: what the modems tried, the peak level of the
  signal before the connection, and a probable cause. For example: no
  signal from the caller, a signal but no V.8, or a modulation that did
  not train.

## The STATS items

The `STATS` reply is one line of `name=value` items, with spaces between
them. A value has no spaces. Items that the engine does not know are not
in the line.

| Item | Value |
|---|---|
| `state` | `idle`, `training`, `online` or `ended` |
| `status` | The status of the call (final line only): the value of `DMODEMSTATUS` |
| `role` | `caller` or `answerer` |
| `elapsed` | Seconds from the start of the call |
| `tried` | The modulations that the modem tried, with commas between them, for example `V92,V32bis,V22bis` |
| `trainpeak` | The highest level of the received signal before the connection, in dBm0. -90 means no signal. |
| `cause` | Why the call ended: `no_carrier`, `local_hangup`, `remote_hangup`, `line_dropped` and other causes |
| `fax` | `1` if the call was a fax |
| `noise` | The noise level, from/to the caller, in dBm0, or `off` |
| `v8` | The V.8 messages that the modem received: `cm`, `jm`, `cm+jm`, or `none` |
| `pending` | Bytes that wait to go to the caller (live only) |
| `modulation`, `protocol`, `compression` | As in `CONNECT` |
| `online` | Seconds online |
| `rate`, `rate0` | The rate now and the rate at the connection, transmit/receive bit/s |
| `symrate`, `carrier` | The symbol rate (Bd) and the carrier frequency (Hz), transmit/receive |
| `symbols` | The number of symbols received |
| `snr` | The SNR in dB |
| `nmse` | The normalized mean square error of the equalizer |
| `rxlevel`, `txlevel` | The receive and transmit levels in dBm0 |
| `rtd` | The round trip delay in ms |
| `nearecho`, `farecho` | The echo levels in dB |
| `freqoffset`, `timingoffset` | The frequency offset (Hz) and the timing offset (ppm) |
| `law`, `digitalloss`, `robbedbits` | V.90 and V.92 only: the law, the digital loss, and the robbed bits that the modem found |
| `retrains`, `renegs` | Local/remote counts |
| `carrierloss` | The number of times the carrier stopped |
| `chars` | Characters sent/received |
| `txlost`, `rxlost` | Characters that were lost |
| `frames`, `resent`, `rxerrors`, `timeouts`, `naks` | The counts of the V.42 or MNP link |

The receivers do not count the symbols that are not correct. Use
`nmse`, `rxerrors` and `resent` for the quality of the line.

## The control commands

The diagnostic engines add these commands to the control channel (file
descriptor 3) of a program in `mode = exec`. The engine sends `OK` or
`ERROR` for each command, as for `X2UP`.

| Command | Function |
|---|---|
| `STATS` | The reply is `STATS <items>` (refer to [The STATS items](#the-stats-items)). |
| `RETRAIN` | Start a retrain. |
| `RENEG` | Start a rate renegotiation. |
| `RATE=<tx>,<rx>` | Set the highest transmit and receive rates in bit/s, then renegotiate. |
| `NOISE=<rx>,<tx>` | Add noise at `<rx>` dBm0 to the received signal and at `<tx>` dBm0 to the transmitted signal. Use `off` for no noise. This command also operates before the modems connect. |

The usual engines (`app_dmodem.so`, `dmodem-ari`, `mod_dmodem.so`) send
`ERROR` for these commands.

## Variables

| Variable | Set by | Function |
|---|---|---|
| `DMODEMSTATS` | `DModemDiag()`, `dmodem-ari-diag` | The final `STATS` items of the call, also for a call that did not connect. `dmodem-dpbx-diag` sends the same items to D-PBX in a statistics event. |
| `DMODEMDIAGINIT` | The dialplan | AT commands, without `AT`, that the engine adds to the `init` of the profile for this call. For example, `+MS=V34,0`. |
| `dmodem_stats` | `dmodem_diag` (FreeSWITCH) | The same as `DMODEMSTATS`. |
| `dmodem_diag_init` | The FreeSWITCH dialplan | The same as `DMODEMDIAGINIT`. |
| `DMODEM_CODEC` | All engines | The codec of the channel, in the environment of the program and in the header. |
| `DMODEM_CALLERNAME` | All engines | The caller ID name, in the environment of the program and in the header. |

## The saved records

The hangup handler saves one record for each call in AstDB:

- `dmodem-diag/cid/<caller ID>`
- `dmodem-diag/ip/<IP address of the caller>`

The record is `<Unix time> <status> <STATS items>`. 9922 reads the
record of the caller ID first, then the record of the address.

Key **M** writes the modulation for the next call to
`/var/lib/dmodem-diag/next/<key>`. The key is the caller ID, or the
address if there is no caller ID. The dialplan reads this file at the
start of the next call, and then deletes it.

To see the records:

```
asterisk -rx "database show dmodem-diag"
```

## Limits

- The diagnostic engine is for tests. Do not use it for production
  lines. The engine does more work for each call.
- The SNR, the NMSE and the echoes come from the V.34 receiver. V.90 and
  V.92 have these values only in the upstream direction of V.34. The
  modulations before V.34 have fewer values.
- The address of the caller is an IPv4 address from PJSIP or chan_sip.
- On a Local channel, the two modems operate faster than real time. Then
  the times on the screen are longer than the real time.

## Tests

`frontend/asterisk/test/diag.sh` loads `app_dmodem.so` and
`app_dmodem_diag.so` together in a private Asterisk. It makes a V.34
call to `DModemDiag()` with a program that reads `STATS` and sends
`RETRAIN`, and a call with no modem that must end with `NOCARRIER`.

```
cmake --build build --target app_dmodem app_dmodem_diag
frontend/asterisk/test/diag.sh
```

`frontend/freeswitch/test/diag.sh` does the same tests in a private
FreeSWITCH, with `mod_dmodem.so` and `mod_dmodem_diag.so` loaded
together.

The tests of the program:

```
cd tools/dmodem-diag && go test ./...
```

The FreePBX module tests (`frontend/freepbx/test/unit.php`) check the
dialplan of a profile with **Diagnostics** set.
