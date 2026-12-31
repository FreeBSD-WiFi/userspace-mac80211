/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    linux/unaligned.h
 * @brief   The kernel's big-endian unaligned stores, with the kernel's value
 *          semantics, for the GPL tree.
 *
 * The BSD compatibility face's linux/unaligned.h defines put_unaligned_be32()
 * as "swap the typed __be32 and store it big-endian". Kernel callers pass a
 * *CPU-order* u32 and expect it written big-endian (include/linux/unaligned.h:
 * __put_unaligned_t(__be32, cpu_to_be32(val), p)); the two are not the same
 * operation. The only compiled consumer is lib/crypto/sha1.c, whose state
 * words go through put_unaligned_be32() when the digest is written. The
 * little-endian forms in the face are already kernel-shaped and are left
 * alone. This header shadows only the GPL include path; the BSD KPI world
 * keeps its own face.
 */
#ifndef WIFI_GPL_SHIM_LINUX_UNALIGNED_H
#define WIFI_GPL_SHIM_LINUX_UNALIGNED_H

#include "linuxkpi_core.h"

#undef get_unaligned_be16
#undef get_unaligned_be32
#undef get_unaligned_be64
#undef put_unaligned_be16
#undef put_unaligned_be32
#undef put_unaligned_be64

#define get_unaligned_be16(p) ((u16)((((const u8 *)(p))[0] << 8) | ((const u8 *)(p))[1]))
#define get_unaligned_be32(p)                                                          \
    ((u32)((((u32)((const u8 *)(p))[0]) << 24) | (((u32)((const u8 *)(p))[1]) << 16) | \
           (((u32)((const u8 *)(p))[2]) << 8) | ((u32)((const u8 *)(p))[3])))
#define get_unaligned_be64(p)                                                          \
    ((u64)((((u64)((const u8 *)(p))[0]) << 56) | (((u64)((const u8 *)(p))[1]) << 48) | \
           (((u64)((const u8 *)(p))[2]) << 40) | (((u64)((const u8 *)(p))[3]) << 32) | \
           (((u64)((const u8 *)(p))[4]) << 24) | (((u64)((const u8 *)(p))[5]) << 16) | \
           (((u64)((const u8 *)(p))[6]) << 8) | ((u64)((const u8 *)(p))[7])))

#define put_unaligned_be16(v, p)                  \
    do {                                          \
        u16 __lkpi_be16v = (u16)(v);              \
        ((u8 *)(p))[0] = (u8)(__lkpi_be16v >> 8); \
        ((u8 *)(p))[1] = (u8)__lkpi_be16v;        \
    } while (0)
#define put_unaligned_be32(v, p)                   \
    do {                                           \
        u32 __lkpi_be32v = (u32)(v);               \
        ((u8 *)(p))[0] = (u8)(__lkpi_be32v >> 24); \
        ((u8 *)(p))[1] = (u8)(__lkpi_be32v >> 16); \
        ((u8 *)(p))[2] = (u8)(__lkpi_be32v >> 8);  \
        ((u8 *)(p))[3] = (u8)__lkpi_be32v;         \
    } while (0)
#define put_unaligned_be64(v, p)                   \
    do {                                           \
        u64 __lkpi_be64v = (u64)(v);               \
        ((u8 *)(p))[0] = (u8)(__lkpi_be64v >> 56); \
        ((u8 *)(p))[1] = (u8)(__lkpi_be64v >> 48); \
        ((u8 *)(p))[2] = (u8)(__lkpi_be64v >> 40); \
        ((u8 *)(p))[3] = (u8)(__lkpi_be64v >> 32); \
        ((u8 *)(p))[4] = (u8)(__lkpi_be64v >> 24); \
        ((u8 *)(p))[5] = (u8)(__lkpi_be64v >> 16); \
        ((u8 *)(p))[6] = (u8)(__lkpi_be64v >> 8);  \
        ((u8 *)(p))[7] = (u8)__lkpi_be64v;         \
    } while (0)

#endif /* WIFI_GPL_SHIM_LINUX_UNALIGNED_H */
