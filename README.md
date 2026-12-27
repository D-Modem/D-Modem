<img src=".github/banner.png" alt="D-Modem/D-Modem: V.92 softmodem over SIP" width="100%">

# D-Modem

[![part of D-Modem suite](https://raw.githubusercontent.com/D-Modem/brand/main/badges/d-modem-suite.svg)](https://github.com/D-Modem)

An open V.92 softmodem. It connects to dial-up modems through a SIP call,
with no modem hardware.

The data pumps, the error correction and the AT command set of D-Modem are
open source. `dmodemd` puts the modem on a SIP line. It gives the computer
a serial port (a pty, a COM port or a socket) to dial from. It can also
operate real telephone-line hardware: the softmodem of an old laptop, Smart
Link and Agere USB modems, and the
[pico-serial](https://github.com/D-Modem/hardware) sticks. On a PBX, it
answers calls through Asterisk, FreeSWITCH or FreePBX.

- V.92, V.90 and V.91 (up to 62667 bit/s between digital modems), V.34 and all older standards down to Bell 103
- Class 1, 2 and 2.0 fax with a built-in fax machine and T.38
- V.42 error correction with V.44, V.42bis and MNP 5 compression, and V.80 for H.324
- Text telephones (V.18), alarm reports, fixed-line SMS, card-terminal fast connect, leased lines and ISDN data calls
- Voice and data together (V.70 DSVD, V.61) and V.150.1 modem relay
- Linux, Windows, macOS and Haiku. The [D-Modem app](https://github.com/D-Modem/app) for Android and iOS uses it

## Quick start

1. Get `dmodemd`. Download the binary for Linux, macOS or Windows from the [nightly release](https://github.com/D-Modem/D-Modem/releases/tag/nightly), or build it from the source with CMake, git and a C++20 compiler:

        cmake -B build && cmake --build build

2. Set your SIP account and start the modem as root. (dmodemd makes the link `/dev/ttyDM0`, and then it runs as `nobody`.)

        export SIP_LOGIN=username:password@sip.example.com
        sudo -E ./build/dmodemd/dmodemd   # or the dmodemd that you downloaded

3. Set your country with `-c` (for example `-c UK`; the default is the USA). Set your SIP provider or PBX to the G.711 law of the PSTN: PCMU (u-law) in North America and Japan, PCMA (A-law) in most other countries, with no transcoding.
4. Open `/dev/ttyDM0` in a terminal program at 115200 bit/s.
5. Type `ATX3`. (SIP has no dial tone.)
6. Dial with `ATDT`.

The [quick start guide](docs/quickstart.md) gives each step for each system: first the binary downloads (Linux, macOS, Windows), then the source builds (Linux, macOS, Docker). It also tells what to do if the call does not connect.

> [!WARNING]
> CI builds the nightly release from `main` each night. It is not a stable release and it is not signed.

## Documentation

The documentation is also a website, [d-modem.github.io/D-Modem](https://d-modem.github.io/D-Modem/). The website has reference pages that a script makes from the code.

- [Quick start guide](docs/quickstart.md): your first call on Linux, macOS or Windows
- [Building](docs/building.md): Linux, Windows, macOS, Haiku, the tests
- [Using dmodemd](docs/usage.md): the SIP account, dialing, answering, fax, voice, SRTP, hardware
- [What the modem does](docs/features.md): all of the standards, in one location
- [The PBX modules](docs/modules.md): Asterisk, dmodem-ari, FreePBX, FreeSWITCH and dmodem-login
- [docs/](docs/README.md): how each part operates, with a page of technical details next to each
- [The AT command reference](docs/at_commands.pdf) (PDF)
- [The Technical Reference Manual](docs/technical_reference.pdf) (PDF): the standards of D-Modem and their implementation
- [Source layout](docs/layout.md), [How it works](docs/how-it-works.md), [Known issues](docs/known-issues.md)

D-Modem started at Aon's Cyber Labs in 2021 ([acknowledgements](docs/acknowledgements.md)).

## The D-Modem suite

| Repository | What it is |
| --- | --- |
| [D-Modem](https://github.com/D-Modem/D-Modem) | The open V.92 softmodem: dmodemd, libdmodem and the Asterisk, FreeSWITCH and ARI modules |
| [app](https://github.com/D-Modem/app) | The D-Modem app for Android and iOS: a dial-up modem on a SIP call |
| [gui](https://github.com/D-Modem/gui) | The D-Modem desktop app for Windows, macOS, Linux and Haiku, with the modem built in |
| [hardware](https://github.com/D-Modem/hardware) | pico-serial: RP2040 serial adapters and phone-line USB sticks |
| [login](https://github.com/D-Modem/login) | dmodem-login: the login, menu and LDAP provider for dial-up callers |
| [bbs](https://github.com/D-Modem/bbs) | A bulletin board for telnet, SSH, TN3270, TN5250 and modem callers |
| [pbx](https://github.com/D-Modem/pbx) | D-PBX: a telephone system for modems, fax, dial-up providers and bulletin boards |
| [brand](https://github.com/D-Modem/brand) | Logos, colours, type, the naming guide and the shared website theme |

## License

D-Modem is copyright the D-Modem Authors, under the GNU Affero General Public License version 3 only ([COPYING](COPYING)), or under a commercial licence from the D-Modem Authors.  See [LICENSING.md](LICENSING.md) for the parts under other licences: the Asterisk module (GPL-2.0) and the interop test binaries in `dsp/test/`, which belong to their owners and are **not** subject to this repository's terms ([dsp/test/NOTICE.md](dsp/test/NOTICE.md)). Contributions come with a contributor agreement ([CONTRIBUTING.md](CONTRIBUTING.md)).
