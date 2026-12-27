# Known issues and future work

- For a server that answers many calls (a BBS, PPP dial-in or fax), `dmodemd -L` is not the best fit. Use one of these items:
  - dmodem-ari together with Asterisk (`frontend/ari/`).
  - The Asterisk module in `frontend/asterisk/`, built for your own Asterisk.
  - The FreeSWITCH module in `frontend/freeswitch/`.

  These items answer with the open modem at V.91, V.90, V.34, V.32bis,
  V.22bis, V.22 or V.21. V.91 is for when another digital modem calls,
  up to 62667 bps in the two directions. With V.90 the modem is the
  digital modem, up to 56000 bps downstream.
- We tested the modem over SIP only with a local Asterisk and a local FreeSWITCH. We did not test it through real PSTN gateways.
- Of V.92, the digital modem has these features:
  - Quick connect (short phase 1) and short phase 2, for V.92 analogue modems that call.
  - PCM upstream (up to 41333 bps upstream in the tests with the HSF and ESS modems, compared with 33600 for V.34, [Interop](interop.md)). `DSP_V92_PCMUP=0` disables it.
  - Fast parameter exchange.
  - Modem-on-hold (`AT+PMH`, `AT+PMHT`). The modem holds the call when an analogue modem accepts a waiting call, and then continues the call. `AT+PMHR` asks the analogue modem to go on hold, but the modems that we use for tests retrain instead.

  V.34, V.90 and V.92 calls negotiate their rates again when the line becomes a little worse or better. This applies in the two directions (our rate, or the rate of the analogue modem). After a line hit or a large change, these calls retrain.
- On a SIP call, dmodemd is always the digital modem. Thus, V.90 must have an analogue modem at the other end. (On modem hardware, `-a` or `--usb`, dmodemd is the analogue modem: refer to [V.90 and V.92: the analogue modem](dsp/v90a.md).) Two digital modems (D-Modem that calls the Asterisk module, or another D-Modem) connect at V.91 instead. On a clean G.711 call, V.91 gives up to 62667 bps in the two directions (about 58700 bps of data through V.42). The rate is lower where the network robs bits or adds a pad. `AT+MS=91` asks for V.91 (or V.34). The default, `AT+MS=92`, offers V.91 together with V.90.
- On Linux, macOS and Haiku, the DTE of dmodemd is only a pty. In the future, a socket can possibly replace the pty there also (on Windows, `--tcp` is available now). Also, command line options can possibly give access to common AT configuration options.
- dmodemd gives the credentials of the account only when the realm of the challenge (401 or 407) is a realm of the account. A realm of the account is the host of the account, the realm that the registrar sent, or a realm in `SIP_REALM`. Some PBXes use a realm that is not their host name. For example, Asterisk uses the realm `asterisk` by default. If you do not register (no `-L`) with such a PBX, set `SIP_REALM` to its realm (`SIP_REALM=asterisk`). If you do not, the call stops with `FAILED 401`. The log then shows the realm that the PBX asked for. Refer to [Using dmodemd](usage.md).
- In some DSP code, the product of two `float` values goes into a `double` sum. Code scanning (CodeQL) reports this as "Multiplication result converted to larger type". The values are bounded signal values, thus the `float` product cannot overflow. These reports are dismissed as false positives. If you change the product to `double`, the results change a little, and the tests that compare recorded transcripts fail. Thus, a change of this type must also update these transcripts.
