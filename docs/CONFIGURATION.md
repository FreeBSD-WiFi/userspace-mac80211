# Configuration

One host role is one profile: a defconfig under `configs/`.  `Kconfig` is the
option tree; the defconfig selects values; the generator renders the files the
host build consumes.  Profile values are not passed as command-line macros.

## Profiles

| Profile | Defconfig | Role | Outputs |
|---|---|---|---|
| `host-sta` | `configs/host-sta.defconfig` | station | `wifi-host`, `wpa_supplicant`, `wpa_cli` |
| `host-ap` | `configs/host-ap.defconfig` | AP | `wifi-host-ap` |

The host Makefile picks the profile by role: `make -C host station` uses
`host-sta`, `make -C host ap` uses `host-ap`.  The station profile builds the
three station binaries; they share the profile and the source manifest.
A different profile of the same role is selected with `PROFILE=<name>` (for
example `make -C host station PROFILE=host-sta`).

## Kconfig options

`Kconfig` contains the host-only options:

- **Host role** (`HOST_ROLE`): station (`HOST_ROLE_STA`) or AP
  (`HOST_ROLE_AP`).  The hidden `WPA_STA` and `HOSTAP_AP` symbols select the
  station or AP source set.
- **USB endpoint depth** (`USB_EP_DEPTH_MODE`): 1, 2 or 4 transfers per
  endpoint, derived into the integer `USB_EP_DEPTH`.  The host profiles use 2.
- **skb pool geometry** (`SKB_POOL`): `std` (48/48/32) or `big` (128/64/64),
  derived into the counts `SKB_POOL_NUM`, `SKB_DATA_POOL_NUM` and
  `SKB_HEAP_HDR_MAX`.  Both host profiles use `big`.

The fixed feature set of the imported Linux stack is not here.  It is in
`manifests/config-mac80211.h`, a component configuration that does not vary by
profile.

## Generated fragment

The generator is `tools/build/kconfig-gen.py`.  The host Makefile runs it
before compiling for the selected profile and writes three files under
`build/<host-build>/config/<profile>/generated/`:

| File | Use |
|---|---|
| `config.mk` | make view; booleans normalized to 1/0 |
| `config.h` | C view, force-included into the build |
| `manifest.json` | inputs, outputs and every symbol value |

The generated `config.h` also carries the few legacy macro names the sources
still consume:

| Generated alias | Kconfig source |
|---|---|
| `LKPI_USB_EP_DEPTH` | `USB_EP_DEPTH` |
| `CONFIG_LKPI_SKB_POOL_NUM` | `SKB_POOL_NUM` |
| `CONFIG_LKPI_SKB_DATA_POOL_NUM` | `SKB_DATA_POOL_NUM` |
| `CONFIG_LKPI_SKB_HEAP_HDR_MAX` | `SKB_HEAP_HDR_MAX` |

The alias table is `tools/build/wifi_config.py`.

## Editing a profile

Edit `configs/<profile>.defconfig`, then rebuild.  The next host Makefile
invocation regenerates the fragment; there is no separate configuration
command.  To validate the Kconfig tree and every defconfig without building:

```sh
python3 tools/build/kconfig-gen.py --validate
```

To generate one profile explicitly:

```sh
python3 tools/build/kconfig-gen.py --profile host-sta \
    --out build/config/host-sta
```

A `-D` macro on a compile or link command is not the profile configuration
channel.  The host Makefile uses a small number of platform/feature flags
(`HOST_LINUX_PORT`, `_GNU_SOURCE`); those are not values from Kconfig.
The station link's runtime socket paths and the standard wpa_supplicant network
configuration are not profile values.  The host takes its paths from
`--control-socket`, `--event-socket` and `--eapol-socket`; `wpa_supplicant`
takes matching `driver_param` tokens (with `WIFI_HOST_*_SOCKET` environment
fallbacks).  The public station configuration is the upstream
`wpa_supplicant.conf` format (`ctrl_interface`, `network` blocks and the
optional `driver_param`).  The compiled station feature set is fixed in
`ports/wpa_lkpi/include/wpa_sta_config.h`: standard Unix ctrl_iface and
config-file backend, internal crypto, WPA2-PSK/open; EAP/TLS/WPA3/WPS/P2P are
not enabled.

## Configuration identity

The manifest records the profile name, the configuration hash, the hashes of
the generator inputs and the generated outputs, and every symbol value.
Changing a defconfig changes the generated header and the manifest entry for
that profile.

## Static checks

`tools/check-static.sh` runs `kconfig-gen.py --validate`, which parses
`Kconfig`, loads every `configs/*.defconfig`, renders each profile and checks
that no generated `CONFIG_*` name collides with the pinned stack configuration.
