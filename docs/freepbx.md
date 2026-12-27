# FreePBX: the D-Modem module

[FreePBX](https://www.freepbx.org/) is a web interface to operate an
Asterisk telephone system. The FreePBX module of D-Modem (for FreePBX 16
and 17) lets you configure D-Modem from that web interface. You do not
have to edit configuration files. It adds **Applications > D-Modem** to
the menu, and it adds a `fwconsole dmodem` command.

It operates with [dmodem-ari](ari.md) (the default, and the one that you
can share) or with [app_dmodem](asterisk.md) on an Asterisk that you
built.

For the generated files, the code and the tests, refer to
[the technical details](freepbx-details.md).

## Installation

1. Install [dmodem-ari](ari.md) next to Asterisk. Add an ARI user in
   **Settings > Asterisk REST Interface Users**. Then enable its systemd
   unit:

       cmake -B build
       cmake --build build --target dmodem-ari
       sudo cmake --install build --component dmodem-ari
       sudo systemctl daemon-reload
       sudo systemctl enable --now dmodem-ari
2. Build the module package:

       cmake --build build --target freepbx_module

   This makes `build/freepbx/dmodem-<version>.tgz`.
3. Upload it in **Admin > Module Admin**. FreePBX gives a warning that it
   is unsigned. This is correct.

   Alternatively, install the module from the command line on the FreePBX
   machine. The `freepbx` component puts the module in
   `/var/www/html/admin/modules`:

       sudo cmake --install build --component freepbx
       sudo fwconsole ma installlocal dmodem
       sudo fwconsole reload

## Use

- **Profiles.** A profile tells where the data of a modem call goes: a BBS
  server, a program (for example `pppd`), or a login. Each profile is a
  destination ("D-Modem") that you can select in inbound routes, IVRs,
  time conditions and other items.
- **People and modems on one number.** Give a profile a **Voice
  extension** (an IVR, a voicemail box or a telephone). If a person calls
  the profile, the call goes to that extension. If a modem calls, the
  modem answers when the extension hangs up, or when the modem of the
  caller asks for data. **Modem voice** sends the
  voice channel of a DSVD or ASVD modem to the same extension while the
  data continues.
- **Fax.** With the fax destination, D-Modem answers as a fax machine and
  saves faxes to a folder. The fax destination is enabled. You can
  disable it in the settings.
- **Fax to email.** A **fax recipient** is a destination that receives a
  fax and sends it by email, as a PDF file, the TIFF file or both. The
  address is the address of the recipient, or of a User Manager user. The
  mail system of the machine must send mail.
- **Send fax.** The **Send fax** tab sends PDF, TIFF and Office files
  with an optional cover page. A fax that fails is tried again, and the
  result can go by email. Ghostscript must be installed, and LibreOffice
  for Office files (off by default: set it in the settings). The
  settings give the numbers that a fax can go to, and the most faxes of
  one sender in one hour. By default, a fax cannot go to feature codes
  or to international or premium-rate prefixes. Scripts can use
  `fwconsole dmodem sendfax`, and programs can use the send API with a
  token.
- **Email to fax.** A message to `<number>@<your fax domain>` from a
  sender on a list becomes a fax. It must also have a PIN in its
  subject, or pass the check of your mail server (DMARC, DKIM or SPF),
  or both. Its attached PDF and TIFF files are sent, with its text on a
  cover page.
- **Faxes.** The **Faxes** tab shows each received and sent fax. You can view it
  as a PDF file, download the TIFF file or delete it. The module can
  delete old faxes.
- **Junk fax control.** A block list and an allow list of caller IDs.
  A blocked fax stays in the **Faxes** tab as `BLOCKED`. It does not go
  by email or to UCP. A **Block** button adds the caller of a fax.
- **Fax recipients in User Manager.** The **Fax (D-Modem)** tab of a
  user or a group makes its users fax recipients. When you delete a
  user, its recipients go too.
- **Bulk Handler.** The CSV files of inbound routes and User Manager
  have columns for D-Modem fax detection and fax recipients.
- **REST API.** Applications of the API module of FreePBX read and
  change the settings and the fax recipients, with their own scopes.
- **Feature code.** `*329` sends a call from an extension to the fax
  destination, to test the fax path.
- **Fax in UCP.** Users see their faxes in a **Fax** widget in the User
  Control Panel. With the send right, they also send and forward faxes.
  You give the rights in User Manager.
- **Fax detection.** The **D-Modem fax** tab of an inbound route
  listens for a fax machine on each call. A fax goes to the fax
  destination (for example a fax recipient). Other calls go to the
  destination of the route.
  With app_dmodem, the route can also listen during the call, and a
  fax heard in an IVR or an announcement goes to the fax destination.
- **T.38 gateway.** In custom dialplan, `DModemFaxGateway` connects a
  fax machine on the audio of one call to T.38 on the other call.
- **Dial out.** Make D-Modem call a remote modem (a BBS or a provider)
  with a profile, from the page or from a script:

      fwconsole dmodem dial <profile> <number>

- **Line check.** Shows the settings on your trunks and extensions that
  can cause problems for a modem call (refer to the subsequent section).
- **Backup.** The Backup & Restore of FreePBX includes the settings,
  profiles, fax recipients and fax detection of D-Modem. `fwconsole dmodem export` and `import` do the same
  from the command line.

After you change an item, click **Apply Config**. If you use dmodem-ari,
restart it after this (`sudo systemctl restart dmodem-ari`). It then
reads the new settings.

## Good modem calls

For fast modem calls (for example V.90), the audio of the call must get to
the modem with no changes. In FreePBX, do these steps:

- On the trunk and the extension of the modem, allow **one** codec only:
  `ulaw` in North America and Japan, `alaw` in other countries. Your
  provider must not convert it.
- Set DTMF to RFC 4733, and disable Fax Detect.
- On the inbound route of the modem, do not use fax detection, call
  recording, or music or an announcement before the modem answers the
  call.

The line check page shows the settings that are still incorrect.

To examine a line, an ATA or a trunk, use the test lines (milliwatt,
quiet line, echo, loop-around). Refer to
[freepbx-testlines.md](freepbx-testlines.md).

To see the statistics of a modem call while it continues, use the
debug line. Refer to [debug-line.md](debug-line.md).
