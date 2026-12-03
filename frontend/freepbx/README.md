# D-Modem for FreePBX

This folder contains the FreePBX module (`dmodem/`) and the test lines
(`testlines/`, refer to
[docs/freepbx-testlines.md](../../docs/freepbx-testlines.md)), and the
debug line (refer to [docs/debug-line.md](../../docs/debug-line.md)). The module
has these parts:

- The profiles of D-Modem as destinations in FreePBX.
- `dmodem.conf` and the dialplan that the module writes for the profiles.
- A check of the PJSIP endpoints for modem calls.

Refer to [docs/freepbx.md](../../docs/freepbx.md).
