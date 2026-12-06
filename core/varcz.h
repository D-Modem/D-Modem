/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varcz.h - the core's V.42bis and V.44 for a V.ARC call's stream
 *              (MDMPRM_VARCZ, struct dp_varcz): link/'s coders with the
 *              largest dictionaries that V.ARC uses (V.42bis 2048
 *              codewords, strings of 250; V.44 2048 codewords, strings
 *              of 255, a history of 6144).
 *
 */

#ifndef DCORE_VARCZ_H
#define DCORE_VARCZ_H

struct dp_varcz;

namespace dcore {

/* The coders of *z: its open(), run() and close(). */
void varcz_coders(struct dp_varcz *z);

} // namespace dcore

#endif /* DCORE_VARCZ_H */
