/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    linux/cache.h
 * @brief   The three cache-line macros the pinned kernel's lib/crypto/aes.c
 *          needs, without the arm64 generated headers.
 *
 * The sparse external tree has no kernel build products (arch/arm64/include/
 * generated/asm/sysreg-defs.h), so including the kernel's real
 * include/linux/cache.h pulls asm/cache.h -> asm/sysreg.h and fails before a
 * single line of AES is compiled. aes.c uses exactly two names from that
 * header: ____cacheline_aligned (table alignment) and L1_CACHE_BYTES (the
 * prefetch stride). This file supplies those and nothing else; it is part of
 * the GPL build's first-party shim directory, not of the BSD KPI face.
 */
#ifndef RK3568_GPL_SHIM_LINUX_CACHE_H
#define RK3568_GPL_SHIM_LINUX_CACHE_H

#ifndef L1_CACHE_SHIFT
#define L1_CACHE_SHIFT		6
#endif
#ifndef L1_CACHE_BYTES
#define L1_CACHE_BYTES		(1 << L1_CACHE_SHIFT)
#endif
#ifndef SMP_CACHE_BYTES
#define SMP_CACHE_BYTES		L1_CACHE_BYTES
#endif
#ifndef ____cacheline_aligned
#define ____cacheline_aligned	__attribute__((__aligned__(SMP_CACHE_BYTES)))
#endif
#ifndef ____cacheline_aligned_in_smp
#define ____cacheline_aligned_in_smp	____cacheline_aligned
#endif
#ifndef ____cacheline_internodealigned_in_smp
#define ____cacheline_internodealigned_in_smp \
	__attribute__((__aligned__(SMP_CACHE_BYTES)))
#endif
#ifndef __read_mostly
#define __read_mostly
#endif
#ifndef __ro_after_init
#define __ro_after_init
#endif

#endif /* RK3568_GPL_SHIM_LINUX_CACHE_H */
