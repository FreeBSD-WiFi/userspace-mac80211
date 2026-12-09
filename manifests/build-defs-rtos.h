/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Build-fixed definitions for the closure census (S4.0). The final image
 * uses the BSP's platform/build_defs.h, which defines the same two switches;
 * the census cannot include that header because it pulls the BSP's generated
 * image_config.h and the board profile is not built until S4.3.
 */
#ifndef WIFI_STACK_BUILD_DEFS_RTOS_H
#define WIFI_STACK_BUILD_DEFS_RTOS_H

#ifndef CMSIS2_BACKEND_FREERTOS
#define CMSIS2_BACKEND_FREERTOS 1
#endif

#ifndef GUEST
#define GUEST 1
#endif

#endif /* WIFI_STACK_BUILD_DEFS_RTOS_H */
