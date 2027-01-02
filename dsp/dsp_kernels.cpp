/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels.cpp - the "base" set of the loops of dsp_kernels.h (the
 *    build's own target: the FPU where it has no vector unit), and the
 *    selection of the set for the CPU at the start.  Empty where the
 *    build has one set.
 */

#include "dsp_kernels.h"

#ifdef DMODEM_KERNEL_DISPATCH

#include <stdlib.h>
#include <string.h>

#include "simd.h"
#define DSPK_NS kern_base
#define DSPK_FN static
#define DSPK_NAME "base"
#include "dsp_kernels_impl.h"
#include "dsp_kernels_table.h"
#undef DSPK_NS
#undef DSPK_NAME

#if defined(__i386__) || defined(__x86_64__)
#define DSPK_X86 1
#include <cpuid.h>
#ifdef _WIN32
#include <windows.h>
#endif
#elif defined(__powerpc__) || defined(__ppc__)
#define DSPK_PPC 1
#if defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#elif defined(__linux__)
#include <sys/auxv.h>
#endif
#elif defined(__arm__)
#define DSPK_ARM 1
#if defined(__linux__) && \
	(!defined(__ANDROID_API__) || __ANDROID_API__ >= 18)
#define DSPK_ARM_AUXV 1
#include <sys/auxv.h>
/* (the bit of NEON in AT_HWCAP: glibc's name, the kernel's name, or the
   value of the kernel's ABI) */
#if defined(HWCAP_ARM_NEON)
#define DSPK_HWCAP_NEON HWCAP_ARM_NEON
#elif defined(HWCAP_NEON)
#define DSPK_HWCAP_NEON HWCAP_NEON
#else
#define DSPK_HWCAP_NEON (1UL << 12)
#endif
#endif
#endif

namespace dsp {

#ifdef DSPK_X86
namespace kern_sse { extern const DspKernels table; }
namespace kern_sse2 { extern const DspKernels table; }
#endif
#ifdef DSPK_PPC
namespace kern_altivec { extern const DspKernels table; }
#endif
#ifdef DSPK_ARM
namespace kern_neon { extern const DspKernels table; }
#endif

const DspKernels *dsp_kernels_active = &kern_base::table;

/* the sets of the build, the best last */
static const DspKernels *const SETS[] = {
	&kern_base::table,
#ifdef DSPK_X86
	&kern_sse::table,
	&kern_sse2::table,
#endif
#ifdef DSPK_PPC
	&kern_altivec::table,
#endif
#ifdef DSPK_ARM
	&kern_neon::table,
#endif
};
static const s32 NSETS = static_cast<s32>(sizeof(SETS) / sizeof(SETS[0]));

#ifdef DSPK_X86
/* returns 1 if the system saves the SSE registers for each thread (its
   documented feature flag), 0 if not.  Windows 95 and NT 4.0 do not;
   IsProcessorFeaturePresent() is not in Windows 95, thus it is found
   at run time.  Other systems: those that we build for all save them */
static s32 x86_os_sse(bool sse2)
{
#ifdef _WIN32
	typedef BOOL(WINAPI * feature_fn)(DWORD);
	HMODULE k = GetModuleHandleA("kernel32.dll");
	feature_fn f = k ? reinterpret_cast<feature_fn>(reinterpret_cast<void *>(
		GetProcAddress(k, "IsProcessorFeaturePresent"))) : nullptr;
	/* (PF_XMMI_INSTRUCTIONS_AVAILABLE 6, PF_XMMI64_ 10) */
	return f && f(sse2 ? 10 : 6) ? 1 : 0;
#else
	(void)sse2;
	return 1;
#endif
}
#endif

/* returns the index in SETS of the best set that the CPU (and its
   system) can use */
static s32 best_set()
{
#ifdef DSPK_X86
	unsigned a, b, c, d;
	/* (__get_cpuid() first finds out if the CPU has CPUID: an early
	   i486 does not) */
	if (!__get_cpuid(1, &a, &b, &c, &d))
		return 0;
	if ((d & bit_SSE2) && x86_os_sse(true))
		return 2;
	if ((d & bit_SSE) && x86_os_sse(false))
		return 1;
	return 0;
#elif defined(DSPK_PPC)
	s32 vec = 0;
#if defined(__APPLE__)
	int v = 0;
	size_t len = sizeof(v);
	if (sysctlbyname("hw.vectorunit", &v, &len, nullptr, 0) == 0)
		vec = v != 0;
#elif defined(__linux__) && defined(AT_HWCAP) && defined(PPC_FEATURE_HAS_ALTIVEC)
	vec = (getauxval(AT_HWCAP) & PPC_FEATURE_HAS_ALTIVEC) != 0;
#endif
	return vec ? 1 : 0;
#elif defined(DSPK_ARM)
	/* (Linux and Android give the CPU's features in AT_HWCAP; other
	   systems: the base set) */
#ifdef DSPK_ARM_AUXV
	return (getauxval(AT_HWCAP) & DSPK_HWCAP_NEON) ? 1 : 0;
#else
	return 0;
#endif
#else
	return 0;
#endif
}

/* see dsp_kernels.h */
const DspKernels *dsp_kernels_find(const char *name)
{
	for (s32 i = 0; i < NSETS; i++)
		if (strcmp(SETS[i]->name, name) == 0)
			return SETS[i];
	return nullptr;
}

/* see dsp_kernels.h */
s32 dsp_kernels_select(const char *name)
{
	const s32 best = best_set();
	for (s32 i = 0; i <= best; i++)
		if (strcmp(SETS[i]->name, name) == 0) {
			dsp_kernels_active = SETS[i];
			return 0;
		}
	return -1;
}

/* the selection at the start: the best set, or DMODEM_SIMD's if the CPU
   has it */
static struct KernelsInit {
	/* selects the best set, then the set that DMODEM_SIMD names */
	KernelsInit()
	{
		dsp_kernels_active = SETS[best_set()];
		const char *e = getenv("DMODEM_SIMD");
		if (e && *e)
			dsp_kernels_select(e);
	}
} kernels_init;

} // namespace dsp

#endif
