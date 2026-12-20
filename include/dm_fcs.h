/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dm_fcs.h - the CRCs of the tree, one time for all of its parts
 *               (dsp, link, core and the front ends):
 *
 *      FCS-16  x^16 + x^12 + x^5 + 1, the register reflected (0x8408):
 *              HDLC, V.42, X.25, PPP (RFC 1662), T.30
 *      FCS-32  the IEEE 802.3 polynomial, the register reflected
 *              (0xEDB88320): V.42, V.ARC, V.wb
 *      CRC-16  x^16 + x^12 + x^5 + 1, most significant bit first
 *              (0x1021): PEP
 *
 *    The bit-by-bit functions are the definitions.  The compiler makes
 *    the octet tables from them (FcsTables), and the code uses the
 *    tables: one table step for each octet, not eight bit steps.
 *
 *    A CRC over a count of bits that is not a whole number of octets
 *    (V.34's INFO and MP, x2's records) stays bit by bit where it is
 *    used (dsp/bits.h v34_crc_bits()).
 *
 *    C++ only.
 *
 */

#ifndef DM_FCS_H
#define DM_FCS_H

#include "dm_types.h"

namespace dm {

/* the FCS-16 register before a frame, and after a whole good frame,
   its FCS included (8.1.1.6.1/V.42) */
const u16 FCS16_INIT = 0xffff, FCS16_GOOD = 0xf0b8;
/* the FCS-32 register before a frame, and after a whole good frame,
   its FCS included (8.1.1.6.2/V.42) */
const u32 FCS32_INIT = 0xffffffff, FCS32_GOOD = 0xdebb20e3;

/* the FCS-16 after one more octet, bit by bit (the definition: the
   table below is from it) */
constexpr u16 fcs16_bits(u16 fcs, u8 c)
{
	fcs ^= c;
	for (s16 i = 0; i < 8; i++)
		fcs = fcs & 1 ? static_cast<u16>(fcs >> 1 ^ 0x8408) :
			static_cast<u16>(fcs >> 1);
	return fcs;
}

/* the FCS-32 after one more octet, bit by bit (the definition: the
   table below is from it) */
constexpr u32 fcs32_bits(u32 fcs, u8 c)
{
	fcs ^= c;
	for (s16 i = 0; i < 8; i++)
		fcs = fcs & 1 ? fcs >> 1 ^ 0xedb88320 : fcs >> 1;
	return fcs;
}

/* the CRC-16 (0x1021, most significant bit first) after one more
   octet, bit by bit (the definition: the table below is from it) */
constexpr u16 crc16_msb_bits(u16 crc, u8 c)
{
	crc = static_cast<u16>(crc ^ c << 8);
	for (s16 i = 0; i < 8; i++)
		crc = crc & 0x8000 ? static_cast<u16>(crc << 1 ^ 0x1021) :
			static_cast<u16>(crc << 1);
	return crc;
}

/* the change of each CRC register by each octet value, made by the
   compiler from the bit-by-bit functions above */
struct FcsTables {
	u16 t16[256]{};
	u32 t32[256]{};
	u16 t16_msb[256]{};

	/* fills the tables */
	constexpr FcsTables()
	{
		for (s16 i = 0; i < 256; i++) {
			t16[i] = fcs16_bits(0, static_cast<u8>(i));
			t32[i] = fcs32_bits(0, static_cast<u8>(i));
			t16_msb[i] = crc16_msb_bits(0, static_cast<u8>(i));
		}
	}
};
inline constexpr FcsTables fcs_tables;

/* the FCS-16 after one more octet: a table step, the same as
   fcs16_bits() */
inline u16 fcs16_add(u16 fcs, u8 c)
{
	return static_cast<u16>(fcs >> 8 ^ fcs_tables.t16[(fcs ^ c) & 0xff]);
}

/* the FCS-32 after one more octet: a table step, the same as
   fcs32_bits() */
inline u32 fcs32_add(u32 fcs, u8 c)
{
	return fcs >> 8 ^ fcs_tables.t32[(fcs ^ c) & 0xff];
}

/* the CRC-16 (0x1021, most significant bit first) after one more
   octet: a table step, the same as crc16_msb_bits() */
inline u16 crc16_msb_add(u16 crc, u8 c)
{
	return static_cast<u16>(crc << 8 ^ fcs_tables.t16_msb[(crc >> 8 ^ c) & 0xff]);
}

/* the FCS-16 register after the n octets at p, from register fcs (not
   inverted: a frame sends ~ of it) */
inline u16 fcs16_block(const u8 *p, size_t n, u16 fcs = FCS16_INIT)
{
	for (size_t i = 0; i < n; i++)
		fcs = fcs16_add(fcs, p[i]);
	return fcs;
}

/* the FCS-32 register after the n octets at p, from register fcs (not
   inverted: a frame sends ~ of it) */
inline u32 fcs32_block(const u8 *p, size_t n, u32 fcs = FCS32_INIT)
{
	for (size_t i = 0; i < n; i++)
		fcs = fcs32_add(fcs, p[i]);
	return fcs;
}

/* the CRC-16 (0x1021, most significant bit first) register after the n
   octets at p, from register crc */
inline u16 crc16_msb_block(const u8 *p, size_t n, u16 crc = 0xffff)
{
	for (size_t i = 0; i < n; i++)
		crc = crc16_msb_add(crc, p[i]);
	return crc;
}

} // namespace dm

#endif
