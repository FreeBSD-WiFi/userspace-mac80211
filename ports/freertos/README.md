# ports/freertos

First-party OS glue for the external LinuxKPI compatibility layer.

- `ulog.h` — the uLog severity vocabulary the KPI headers include. The KPI
  only needs the enum; the console sink is the image's own. BSD-3-Clause.
- CMSIS-RTOS2 comes from the BSP (`../platform/os/cmsis2`); this directory
  only carries what the external KPI expects but the BSP does not own.

No GPL content belongs here.
