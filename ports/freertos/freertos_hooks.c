/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    freertos_hooks.c
 * @brief   The radio image's FreeRTOS tick hook: advance the Linux
 *          compatibility layer's jiffies clock.
 *
 * The KPI face keeps `jiffies` as a plain variable and expects the platform
 * tick hook to call lkpi_tick_advance() once per tick (the FreeBSD port arms a
 * one-tick callout instead). Without this hook jiffies stays 0: mac80211's
 * MLME time comparisons then never see a timeout, the association timer
 * re-arms at the 1 ms clamp forever, and the assoc never leaves. The defect
 * and its mechanism are recorded in external/linuxkpi/linuxkpi_core.c next to
 * lkpi_tick_advance() ("2026-11-11 C5-open").
 *
 * The BSP's FreeRTOSConfig enables configUSE_TICK_HOOK and exports a weak
 * empty vApplicationTickHook; this strong definition replaces it in the radio
 * image only.
 */

#include "FreeRTOS.h"
#include "task.h"

#include "linuxkpi_core.h"

void
vApplicationTickHook(void)
{
	lkpi_tick_advance();
}
