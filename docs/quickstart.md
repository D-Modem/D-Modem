# Quick start

This guide gives the minimum steps to make your first call with D-Modem.
Select one method. A binary download is the fastest method. Build from the
source only if you want to change the code or if there is no binary for your
system.

Download a binary:

- [Linux](#linux-binary)
- [macOS](#macos-binary)
- [Windows](#windows-binary)

Build from the source:

- [Linux](#linux-build)
- [macOS](#macos-build)
- [Docker](#docker)

Then, do the steps in [Set the country and the G.711 law](#set-the-country-and-the-g711-law)
and [Make your first call](#make-your-first-call).

## Before you start

You must have these items:

- **A SIP account.** Get the user name, the password and the server name
  from your SIP provider or from your PBX. If you do not have an account,
  use `SIP_LOGIN=anonymous`. In this mode, you can dial only SIP URIs (for
  example `ATDsip:bbs@example.com`), not telephone numbers.
- **A number to dial.** For example, a BBS, a dial-up server or the modem
  of a friend.

> [!NOTE]
> D-Modem puts the modem on a SIP call. Thus, you do not need modem
> hardware.

## Download a binary

The binaries are in the
[nightly release](https://github.com/D-Modem/D-Modem/releases/tag/nightly).
`SHA256SUMS` in the release gives the checksum of each file.

> [!WARNING]
> CI builds the binaries from `main` each night. They are not a stable
> release and they are not signed.

### Linux binary

1. Download `dmodem-linux-x86_64.tar.gz` and extract it. On Alpine (musl),
   use `dmodem-linux-musl-x86_64.tar.gz`.

        curl -LO https://github.com/D-Modem/D-Modem/releases/download/nightly/dmodem-linux-x86_64.tar.gz
        tar xzf dmodem-linux-x86_64.tar.gz

2. Set your SIP account and start the modem as root:

        export SIP_LOGIN=username:password@sip.example.com
        sudo -E ./dmodem-linux-x86_64/dmodemd

    The modem makes the link `/dev/ttyDM0` and then runs as the user
    `nobody`. Keep this terminal open. To stop the modem, push Ctrl+C.

> [!NOTE]
> If you start the modem as a user that is not root, the modem cannot
> make `/dev/ttyDM0`. Then it shows the name of the device to use, for
> example `/dev/pts/3`. Use that name in the subsequent steps.

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

### macOS binary

The binary operates on macOS 11 (Big Sur) and later, on Apple silicon and
on Intel Macs.

1. In Terminal, download `dmodemd-macos-universal.tar.gz` and extract it:

        curl -LO https://github.com/D-Modem/D-Modem/releases/download/nightly/dmodemd-macos-universal.tar.gz
        tar xzf dmodemd-macos-universal.tar.gz

2. Make the data folder one time:

        sudo mkdir -p /var/lib/dmodem

3. Set your SIP account and start the modem as root:

        export SIP_LOGIN=username:password@sip.example.com
        sudo -E ./dmodemd-macos-universal/dmodemd

> [!TIP]
> If you download the file with a web browser, macOS can refuse to start
> the program, because it is not signed. Then use
> `xattr -d com.apple.quarantine dmodemd-macos-universal/dmodemd`.

> [!NOTE]
> If macOS does not let the modem make `/dev/ttyDM0`, use the device name
> that the modem shows when it starts. [D-Modem on macOS](macos.md) gives
> more information.

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

### Windows binary

1. Download one file:

    | File | Windows versions |
    |---|---|
    | `dmodemd-win7-x64.exe` | Windows 7 and later, 64 bit |
    | `dmodemd-win98.exe` | Windows 98 SE and later, 32 bit |
    | `dmodemd-win95.exe` | Windows 95, NT 4.0 and later, 32 bit |

2. Open a Command Prompt in the folder of the file. Set your SIP account
   and start the modem:

        set SIP_LOGIN=username:password@sip.example.com
        dmodemd-win7-x64.exe -d1

    The Windows firewall asks one time if the modem can use the network.
    Let it use the network.

3. The modem waits for a TCP connection on `127.0.0.1` port `2323`. In
   [Make your first call](#make-your-first-call), use a raw TCP connection
   to this address in place of the serial device. For example, use PuTTY
   (connection type "Raw") or `telnet 127.0.0.1 2323`.

> [!TIP]
> To use the modem as a COM port or as a modem in Device Manager, refer to
> [D-Modem on Windows](windows.md).

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

## Build from the source

[Building](building.md) gives all of the build options.

> [!IMPORTANT]
> The build downloads libre (the SIP library) and Mbed TLS. Thus, the
> computer must have internet access.

### Linux build

1. Install the tools. On Debian and Ubuntu, use this command:

        sudo apt install cmake g++ git

    On Fedora, use `sudo dnf install cmake gcc-c++ git`. On Alpine, use
    `apk add cmake g++ git make linux-headers`.

    For USB modems and softmodem hardware, also install `libusb-1.0-0-dev`
    and `libasound2-dev`. For the quick start, you do not need them.

2. Get the source and build `dmodemd`:

        git clone https://github.com/D-Modem/D-Modem.git
        cd D-Modem
        cmake -B build
        cmake --build build --target dmodemd

3. Set your SIP account and start the modem as root:

        export SIP_LOGIN=username:password@sip.example.com
        sudo -E ./build/dmodemd/dmodemd

> [!NOTE]
> The notes of the [Linux binary](#linux-binary) also apply here.

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

### macOS build

1. Install the command line tools of Apple and CMake:

        xcode-select --install
        brew install cmake

2. Get the source and build `dmodemd`:

        git clone https://github.com/D-Modem/D-Modem.git
        cd D-Modem
        cmake -B build
        cmake --build build --target dmodemd

3. Make the data folder one time, then set your SIP account and start the
   modem as root:

        sudo mkdir -p /var/lib/dmodem
        export SIP_LOGIN=username:password@sip.example.com
        sudo -E ./build/dmodemd/dmodemd

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

### Docker

1. Build the image:

        git clone https://github.com/D-Modem/D-Modem.git
        cd D-Modem
        docker build -t dmodem .

2. Start the modem:

        docker run --rm -it --name dmodem --network host \
            -e SIP_LOGIN=username:password@sip.example.com dmodem -d1

    Without an option after `dmodem`, the container shows only the help
    of `dmodemd`.

3. The modem device is in the container. To open it, use a second
   terminal:

        docker exec -it dmodem sh -c 'apk add picocom && picocom -b 115200 /dev/ttyDM0'

    In [Make your first call](#make-your-first-call), start at step 2.

**Next:** go to [Set the country and the G.711 law](#set-the-country-and-the-g711-law).

## Set the country and the G.711 law

> [!IMPORTANT]
> Do these two steps before your first call. If they do not agree with the
> telephone network (PSTN) of the far end, the modem can connect slowly or
> not at all.

1. **The country.** The country sets the tones, the dial pause and the
   other rules of the line. The default is the USA. You can set the country
   in two ways:

    - **On the command line.** Add `-c` and the name of the country to the
      start command. For example:

            sudo -E ./build/dmodemd/dmodemd -c UK

        On Windows, use `dmodemd-win7-x64.exe -c UK`. With Docker, add
        `-c UK` after `-d1`. `dmodemd --countrylist` shows the names and
        their codes.

    - **With an AT command.** Type `AT+GCI=` and the hexadecimal code of
      the country, for example `AT+GCI=B4` for the UK. `AT+GCI=?` shows the
      codes.

    `ATI7` shows the country that the modem uses now.

    [Appendix A, Country Codes](at_commands.pdf#nameddest=section.app.A) of
    the AT command reference gives each country with its `-c` name and its
    `+GCI` code.

2. **The G.711 law.** The telephone network uses one of two laws to code
   the audio:

    | Law | SIP codec | Where |
    |---|---|---|
    | u-law | PCMU (G.711u) | North America and Japan |
    | A-law | PCMA (G.711a) | Europe and most other countries |

    dmodemd offers the two codecs on each call, and it uses the codec that
    the call gets. Thus, set the law on your SIP provider or your PBX. Use
    only the codec of the PSTN where the call goes to the telephone network.

> [!WARNING]
> `AT&W` does not save the country. When the modem starts again, the
> country is the country of `-c`, or the USA. Thus, to keep a country, put
> `-c` in the start command.

> [!CAUTION]
> Do not let the provider or the PBX change one law to the other
> (transcoding). V.90 and V.92 cannot operate through transcoding, and V.34
> can become slower.

**Next:** go to [Make your first call](#make-your-first-call).

## Make your first call

1. In a second terminal, open the modem device at 115200 bit/s. For
   example, use one of these commands:

        sudo screen /dev/ttyDM0 115200
        sudo picocom -b 115200 /dev/ttyDM0

    The device is in the group `dialout`. If your user is in this group,
    you do not need `sudo`.

2. Type `AT` and push Enter. The modem sends `OK`.

3. Type `ATX3`. A SIP call has no dial tone, and this command tells the
   modem not to wait for one.

4. Dial the number with `ATDT`. For example:

        ATDT5551234
        CONNECT 33600

    You can also dial a SIP URI, for example `ATDsip:bbs@example.com`.

5. Now the terminal sends your text to the far end. To go back to command
   mode, wait one second, type `+++` and wait one second again. To hang
   up, type `ATH`.

> [!TIP]
> To answer calls, start the modem with `-L`. The modem then registers with
> your SIP provider and answers when you type `ATA`, or by itself with
> `ATS0=1`.

## If the call does not connect

| Problem | What to do |
|---|---|
| `NO DIALTONE` | Type `ATX3` before you dial. |
| `NO CARRIER` immediately | Make sure that `SIP_LOGIN` is correct. With `SIP_LOGIN=anonymous`, dial a SIP URI, not a number. |
| `NO CARRIER` after the modem sounds | Make sure that the country and the G.711 law agree with the PSTN of the far end. Then select a slower modulation, for example `AT+MS=132,0,4800,9600` (V.32bis, 4800 to 9600 bit/s), and dial again. |
| You must have more data | Start the modem with `-d9`. Set `SIP_LOG_LEVEL=5` for more SIP data. |

[Known issues](known-issues.md) gives more problems and their solutions.

## Next steps

- [Using dmodemd](usage.md): fax, voice, SRTP, T.38 and the settings of the
  SIP line.
- [Building](building.md): all of the build options, Haiku and the tests.
- [The PBX modules](modules.md): use D-Modem with Asterisk, FreePBX or
  FreeSWITCH.
- [The AT command reference](at_commands.pdf) (PDF).
