# FreePBX: test lines

[`dmodem-testlines.conf`](../frontend/freepbx/testlines/dmodem-testlines.conf)
is Asterisk dialplan. It adds telephone company test lines to FreePBX 16
and 17, or to Asterisk without FreePBX. Use the test lines to examine a
line, an ATA, a trunk or a modem. You do not need a FreePBX module.

## The test lines

| Number | Name | What the caller gets |
|---|---|---|
| 958 | ANAC | The line says the caller ID number two times. |
| 9901 | 1004 Hz tone | A continuous 1004 Hz tone at 0 dBm0. |
| 9902 | Milliwatt line (102 type) | 1004 Hz at 0 dBm0, 9 s on and 1 s off. |
| 9903 | Quiet termination (100 type) | The line answers and sends silence. |
| 9904 | Echo | The line sends back all audio. It plays no prompt. |
| 9905 | Loop-around, low side | 1004 Hz until a call to 9906 connects. |
| 9906 | Loop-around, high side | A connection to the call on 9905. |
| 9907 | Answer supervision | 6 s of ringing, an answer, 5 s of 1004 Hz, then a hangup. |
| 9908 | Ringing | Ringing with no answer. |
| 9909 | Busy | Busy tone. |
| 9910 | Reorder | Reorder (congestion) tone. |
| 9911 | Answer tone, 2100 Hz | The V.25 ANS tone, with no phase reversals. |
| 9912 | Answer tone, 2225 Hz | The Bell 103 and Bell 212A answer tone. |
| 9913 | DTMF readback | Push digits and then `#`. The line says the digits. |

The lines that play a tone or silence stop after 10 minutes. The modem
answer tones stop after 60 s.

## Installation

1. Copy the file to the FreePBX machine:

       sudo install -m 644 frontend/freepbx/testlines/dmodem-testlines.conf /etc/asterisk/

   Alternatively, from a CMake build:

       sudo cmake --install build --component freepbx-testlines

2. Add these lines to `/etc/asterisk/extensions_custom.conf`. If
   `[from-internal-custom]` is already in the file, add only the
   `include` line below it.

       #include dmodem-testlines.conf

       [from-internal-custom]
       include => dmodem-testlines

   You can edit this file in the web interface with **Admin > Config
   Edit**, if that module is installed.

3. Load the dialplan:

       sudo fwconsole chown
       sudo fwconsole reload

4. From an extension, dial `9901`. You hear the tone.

## Calls from outside

The `include` line makes the test lines available to your extensions
only. To send an inbound call to a test line, do these steps:

1. In **Admin > Custom Destinations**, add a destination. Set the target
   to `dmodem-testlines,<number>,1`. For example,
   `dmodem-testlines,9902,1` is the milliwatt line.
2. In **Connectivity > Inbound Routes**, set the destination of the DID
   to that custom destination.
3. Click **Apply Config**.

## Different numbers

If the numbers are already in use on your system, change the extension
names in `dmodem-testlines.conf`. Then run `fwconsole reload`. Keep 9905
and 9906 together, because the high side looks for a call on the low
side.

To give a test line a second number, go to **Applications > Misc
Applications**. Set the feature code to the new number, and the
destination to the custom destination of the test line.

## The loop-around

The loop-around connects two calls. Call 9905 first. You hear 1004 Hz.
Then make a second call to 9906. The two calls connect.

Asterisk connects the two calls directly, with no mixing. Thus two modems
can call each other through FreePBX. For example, D-Modem dials `9905` and
a physical modem on an ATA dials `9906`. Then the modems train as on a
direct line.

Only one call can wait on 9905. A second call to 9905 gets busy tone. A
call to 9906 with no call on 9905 gets reorder tone.

## Notes

- **Quiet termination.** 9903 sends audio frames that contain silence. It
  does not stop the audio. Thus you can measure the noise of the line and
  of the codec.
- **Modem answer tones.** 9911 and 9912 send a tone only. No modem
  connection follows. A calling modem detects the answer and then stops.
  For a real modem answer, use D-Modem (refer to [freepbx.md](freepbx.md)).
- **Echo.** Feature code `*43` of FreePBX plays a prompt before the echo
  starts. 9904 starts the echo immediately.
- **DTMF readback.** The line hangs up after three tries with no digits.
- **Codecs.** A codec that compresses the audio (for example G.729)
  changes the tones. For the tone tests, use `ulaw` or `alaw` only.

## FreePBX feature codes

FreePBX has some test lines of its own in **Admin > Feature Codes**:
Echo Test (`*43`), Speaking Clock (`*60`) and Speak Your Exten Number
(`*65`).

To change a feature code, do these steps:

1. In **Admin > Feature Codes**, find the feature.
2. Set **Customize** to **Yes**.
3. Type the new code.
4. Click **Submit**, then **Apply Config**.

To disable a feature code, set it to **Disabled**.
