/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Types the kernel GPL headers name but the BSD face does not carry. They are
 * ABI-shaped aliases, not GPL code: uid/gid are unsigned int in Linux, and
 * raw_spinlock_t is the face's spinlock_t (the host OSAL lock is a mutex;
 * rwsem.h's inline assertions never run in the host build).
 */
#ifndef KPI_TYPES_COMPAT_H
#define KPI_TYPES_COMPAT_H

typedef unsigned int	uid_t;
typedef unsigned int	gid_t;

#include "linuxkpi_core.h"
typedef spinlock_t	raw_spinlock_t;

#ifndef asmlinkage
#define asmlinkage
#endif

#endif /* KPI_TYPES_COMPAT_H */
