/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The tiny lwIP os/mbox face the imported NXP entry uses.  Only supp_main.c's
 * event queue touches it on this path; host/lwip_shim.c implements it with
 * pthreads.
 */
#ifndef HOST_LWIP_SYS_H
#define HOST_LWIP_SYS_H

#include <stdint.h>
#include "lwip/err.h"

typedef uint32_t u32_t;
typedef uint8_t u8_t;

struct host_mbox;
typedef struct host_mbox *sys_mbox_t;

#define SYS_ARCH_TIMEOUT	0xffffffffUL
#define SYS_MBOX_EMPTY		SYS_ARCH_TIMEOUT

err_t sys_mbox_new(sys_mbox_t *mbox, int size);
void sys_mbox_free(sys_mbox_t *mbox);
void sys_mbox_post(sys_mbox_t *mbox, void *msg);
err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg);
u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg);
#define sys_mbox_tryfetch(mbox, msg)	sys_arch_mbox_tryfetch((mbox), (msg))
int sys_mbox_valid(sys_mbox_t *mbox);
void sys_mbox_set_invalid(sys_mbox_t *mbox);

#endif
