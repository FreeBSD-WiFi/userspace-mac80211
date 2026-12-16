# ports/sdio

The first-party **BSP-backed SDIO backend** of the linuxkpi SDIO seam
(`lkpi_sdio_be_ops`): the board's generic SDIO host interface
(`cherryusb_rk3568/platform/sdio/sdio_host.h`) mapped onto the seam's seven
operations, plus the card-interrupt upcall that wakes the engine's pump.

| File | Role |
|---|---|
| `lkpi_sdio_bsp.c` | `card_init` / `card_deinit`, `io_direct` / `io_extended`, `set_block_size`, `irq_pending`, `card_irq_mode`; installs the card-interrupt callback in `card_init`; the callback calls `lkpi_sdio_pump_notify()` |
| `lkpi_sdio_bsp.h` | `lkpi_sdio_bsp_install()` entry point (call once before `lkpi_sdio_start()`) |
| `README.md` | this file |

## Role and boundary

The engine (`linuxkpi/bus/sdio.c`) is adapter-neutral and owns Linux SDIO
semantics: the bus claim, function power-up, transfer splitting, block-size
bookkeeping, the interrupt pump and the `sdio_driver` registry. This adapter
is deliberately thin:

- `card_init` obtains the board's host with `sdio_host_get(0)`, installs the
  card-interrupt callback with `sdio_host_irq_set_callback()`, brings the card
  up with `sdio_host_card_init()` and maps `struct sdio_host_card_info` onto
  `struct lkpi_sdio_be_card_info` field by field.
- `io_direct` / `io_extended` pass the transfer, count and mapped
  `LKPI_SDIO_BE_F_*` flags through to `sdio_host_io_direct()` /
  `sdio_host_io_extended()`. The host's chunking, alignment and staging
  discipline is the BSP's job and stays in the BSP, never here.
- `set_block_size`, `irq_pending` and `card_irq_mode` map one-for-one onto the
  matching `sdio_host_*` calls.
- Errors pass through: the BSP's `SDIO_HOST_ERR_*` numbering intentionally
  mirrors the seam's `LKPI_SDIO_BE_ERR_*` family (both follow the imported
  SDIO stack's status numbers), so the return value needs no relabelling.
- The card-interrupt callback runs in interrupt context and does nothing but
  call `lkpi_sdio_pump_notify()`. `card_deinit` masks the line before tearing
  the card down.

No fsl_sdmmc header or type appears in this directory: the BSP owns the SDIO
stack below `<sdio/sdio_host.h>`.

## Source and license

BSD-3-Clause, first party. The behavior/error mapping was written against the
precedent's `third-party/fsl_sdmmc/ports/lkpi_sdio_fsl.c` shape, but this
adapter sits on the board's generic SDIO interface, not on fsl_sdmmc.

The engine itself lives in `linuxkpi/bus/` and was copied from the sibling
reference `project_linux_wcam/freewificam` at pin `57a7fb13`
(`components/liblinux80211/bus/{sdio.c,sdio_be.c,linuxkpi_sdio.h}`, BSD-3),
with one target adaptation: `sdio.c`'s single raw `printf` became
`lkpi_printf` (the KPI world has no libc `printf` declaration and its
closure allowlist carries only the declared KPI/newlib surface).

## Build wiring

- `KPI_SRCS` (relative to `linuxkpi/`): `bus/sdio.c bus/sdio_be.c`
  (the engine header is `linuxkpi/bus/linuxkpi_sdio.h`, on
  `-I$(LINUXKPI_DIR)/bus`).
- `PORT_SRCS`: `ports/sdio/lkpi_sdio_bsp.c`.
- Include roots: the existing `KPI_INC` entries
  `-I$(LINUXKPI_DIR)/include`, `-I$(LINUXKPI_DIR)`,
  `-I$(LINUXKPI_DIR)/include/linux80211`, `-I$(LINUXKPI_DIR)/bus`, plus
  `-I$(BSP)/platform` for `<sdio/sdio_host.h>` and the CMSIS/FreeRTOS/BSP
  roots already in `KPI_INC`. No new include root is required if the app
  forward-declares `lkpi_sdio_bsp_install()`; including `lkpi_sdio_bsp.h`
  needs `-I$(ROOT)/ports/sdio`.

## Verification

Static sanity only in this task (no board run): the three files compile with
`aarch64-none-elf-gcc` using the `rk3568-8189fs-sdio` generated config and
the current `KPI_INC`-equivalent flags with `CONFIG_LKPI_CENSUS` both off and
on (`-fsyntax-only`), and the census-off build compiles to objects and
archives through the current Makefile (`kpi` target, 25 objects including
these three). Observed warnings are the shared `__must_check` redefinition
from the KPI include order (also present on the existing USB engine) and,
with the census off, the reference engine's own unused
`lkpi_sdio_claim_violation_noted` variable; neither comes from the adapter.
