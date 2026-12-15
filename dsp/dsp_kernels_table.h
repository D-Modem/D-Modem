/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels_table.h - the table of one set of instructions
 *    (dsp_kernels.h).  This file has no include guard: a file of one set
 *    includes it after dsp_kernels_impl.h, with DSPK_NS set and
 *    DSPK_NAME the set's name.
 */

namespace dsp {
namespace DSPK_NS {

/* the loops of this set */
extern const DspKernels table;
const DspKernels table = {
	DSPK_NAME,
	dot, dot2, dot_rev, pow_rev, axpy_rev, axpy_slope_rev,
	dot_split, lerp_dot_split, lerp_dot,
	cdot, cdot_diff, cpow_sum, clms,
	goertzel,
	dot_pow, dot_even, dot2_pow, axpy, axpy_rot,
	lerp_dot_d, dot_d, dot_cd, dot_d_sym, dot_cd_sym, ls_rank1,
};

} // namespace DSPK_NS
} // namespace dsp
