# Symmetric x2

Symmetric x2 is the x2 mode of U.S. Robotics for a call between two
digital modems, for example two D-Modems on SIP, or D-Modem and a
U.S. Robotics I-modem on ISDN. The two directions use PCM at the same
rate: **64000 bit/s**, or 56000 bit/s on a line with robbed bits.

**How to use it**: set `AT+MS=X2` on the two modems. Each modem must be on
a digital line. When the two modems can do symmetric x2, they select it
themselves. Otherwise the call is asymmetric x2 (56000 down) or V.34.
If the symmetric startup fails, the two modems go back to V.34 and
continue the call.
`DSP_X2S=0` disables symmetric x2.

The path between the two modems must carry each G.711 octet with no
change. For the specification (the start-up, the rate rule, the data mode
and the limits), refer to [the technical details](x2-symmetric-details.md).
