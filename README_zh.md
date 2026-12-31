# wifi-stack（主机用户态）

在普通用户态进程中运行真实的 Linux 无线栈。`cfg80211`、`mac80211` 与 `rtw88` USB
驱动编译在一个精简的 BSD LinuxKPI 兼容层上，底层使用本仓维护的 POSIX OSAL，通过
libusb 驱动 RTL8822BU 或 RTL8821CU 网卡，并以 TAP 接口接入主机网络栈。

station 角色拆成三个进程：`wifi-host` 拥有无线栈、网卡和 TAP 接口；`wpa_supplicant`
是标准的上游 wpa_supplicant 2.12 程序，提供上游 `main()`、`wpa_supplicant.conf`、
标准 Unix 控制接口以及配套的 `wpa_cli`；它通过一套面向 `wifi-host` 的事件驱动
`wpa_driver_ops`（`-D lkpi`）和私有 Unix socket 接入无线栈。AP 角色仍把上游
hostapd 2.12 放在 `wifi-host-ap` 进程内。

仓库保留历史目录名。构建只面向主机用户态：真实协议栈不进入内核，内核只能看到 TAP
接口。

## 这是什么

```text
wifi-host 进程                    wpa_supplicant 进程                 wpa_cli
  TAP uwifi0 <-> lkpinetif         上游 main() + config_file           标准 CTRL 命令
        |                            + ctrl_iface（Unix socket）        通过 /var/run/wpa_supplicant/
        |  EAPOL 分流                 标准 eloop                          uwifi0
        |                            ports/wpa_lkpi/ 驱动与 l2
        |                              （driver_lkpi、l2_packet_lkpi）
        |
        |  私有 station 链路：
        |    控制 socket  <--- 驱动请求/响应 ---
        |    事件 socket  ---> scan/assoc/disconnect --->
        |    EAPOL socket <--> 802.1X 帧
        |
  cfg80211 + mac80211 + rtw88
        |
  LinuxKPI + POSIX OSAL（lkpi_os）
        |
  libusb 后端（host/usb_libusb.c）
        |
  RTL8822BU / RTL8821CU USB 网卡
```

station 的三个私有 socket 默认位于 `/var/run`，均为 `AF_UNIX` `SOCK_SEQPACKET`：

- `wifi-host-control.sock`：同步驱动操作（初始化、频段、扫描、扫描结果枚举、
  连接、连接状态、密钥、断开、READY）；
- `wifi-host-event.sock`：host 到 supplicant 的异步事件（扫描完成、关联/关联拒绝、
  去认证）；
- `wifi-host-eapol.sock`：双向 802.1X 帧。

`wifi-host --serve` 创建监听，`wpa_supplicant` 在驱动初始化时连接三个 socket。TAP
由 host 拥有，并在 supplicant 报告链路 ready 时创建。supplicant 退出后 host 会拆除
TAP 并接受新的客户端；host 退出后 supplicant 也随之退出。

station 对外的控制接口是**标准的 wpa_supplicant Unix `ctrl_iface`**，默认即
`/var/run/wpa_supplicant/uwifi0`。`wpa_cli` 就是针对该接口的标准上游客户端。
私有的 `wifi-host-*.sock` 不是对外管理接口。

扫描模式通过 cfg80211 自身的 nl80211 handler 链注入扫描。主机支持 RTL8822BU
（`0bda:b82c`）与 RTL8821CU（`0bda:c820`，初始为 `0bda:1a2b` ZeroCD 模式）；设备在
运行时选择。

## 状态

- station 角色构建 `wifi-host`、`wpa_supplicant` 与 `wpa_cli`；AP 角色构建
  `wifi-host-ap`。
- rtw88 的 LED class device 已绑定到 mac80211 的 throughput trigger：无线开启且
  链路空闲时 LED 常亮，有流量时闪烁，trigger 停止时熄灭。
- station 的对外控制面使用标准上游接口：
  `wpa_supplicant -i IFNAME -c /path/wpa_supplicant.conf -D lkpi`、标准的
  `wpa_supplicant.conf` 解析、Unix `ctrl_iface` 以及 `wpa_cli` 命令；底层的
  station 链路协议是私有且带版本号的。
- 安全特性集仍是本移植已有的 WPA2-PSK/open 与内部 crypto。EAP/TLS、WPA3/SAE、
  WPS、P2P 和 D-Bus 在本构建中未编译；标准控制/配置接口齐全，但这些可选上游特性
  不在当前功能集内。选项参考见 [`host/README.md`](host/README.md)。
- station 链路回归（`tests/host/sta-link`）用真实控制/事件/EAPOL socket 服务端和
  客户端加 stub cfg80211 接缝验证，无网卡即可运行并通过。
- 标准 station 回归（`tests/host/wpa-standard`）运行真实的 `wpa_supplicant` 与
  `wpa_cli`，通过假 host 覆盖配置解析、ctrl_iface 命令、scan-done/关联事件、本地与
  远端断开、READY 与 save_config。
- 主机 AP runtime 回归（`tests/host/hostap-runtime`）在 stub cfg80211 层上通过。
- station 使用上游 wpa_supplicant 2.12，AP 使用上游 hostapd 2.12。拆分后的 station
  已有主机回归覆盖，并在 FreeBSD 15.1 + RTL8822BU 上记录了一次 5 GHz WPA2-PSK
  真机台架验证；详见 [`docs/TESTING.md`](docs/TESTING.md)。此前基于进程内 station
  的 2.4 GHz / 5 GHz 台架结果属于历史记录。
- 进程内 `wlan0` 不是内核 net_device。Linux 与 FreeBSD 只看到 TAP 接口；没有内核
  generic-netlink socket 或 `iw` 集成。
- 选项与当前限制见 [`host/README.md`](host/README.md)，FreeBSD 目标见
  [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md)。

## 依赖

- Linux x86_64 或 FreeBSD amd64，具备 C 编译器、GNU make、`python3`、
  `pkg-config` 与 libusb-1.0 开发文件。
- Linux 使用 `make`；FreeBSD 使用 `gmake`。
- station 与 AP 模式需要 TUN/TAP 设备及配置权限。Linux 使用 `/dev/net/tun`；
  FreeBSD 使用瞬态 `/dev/tap` 设备。
- station 各进程通常以同一用户运行（访问网卡和 TAP 通常需要 root），私有 socket
  与默认 `ctrl_iface` socket 权限为 0600。
- 运行真实网卡需要 `tools/fetch-firmware.sh` 按固定 hash 拉取的 `rtw88` 固件，
  固件不入库。

## 快速开始

```sh
git clone --recurse-submodules https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

`setup-dev.sh` 检查主机工具链与 libusb，拉取固件并构建两个角色；在 FreeBSD 上选择
`gmake`。Linux 无线核心与驱动仓库以及两个 supplicant vendor 仓库都是保留历史的
submodule，
`--recurse-submodules` 会一并检出；已有检出可执行
`git submodule update --init --recursive`。手动步骤：

```sh
tools/fetch-firmware.sh
make -C host -j4              # FreeBSD 上用 gmake -C host
make check                    # 静态门 + host 构建 + host 回归
```

## Profile 与产物

一个主机角色对应一个 profile：`configs/` 下的 defconfig。生成的配置片段位于
`build/<host-build>/config/<profile>/generated/`。

| Profile | 角色 | 二进制 | USB 深度 | skb 池 |
|---|---|---|---|---|
| `host-sta` | station | `wifi-host`、`wpa_supplicant`、`wpa_cli` | 2 | big (128/64/64) |
| `host-ap` | AP | `wifi-host-ap` | 2 | big (128/64/64) |

Linux 产物为 `build/linux-host/wifi-host`、
`build/linux-host/drivers/rtw88.so`、
`build/linux-host/wpa_supplicant`、`build/linux-host/wpa_cli` 与
`build/linux-host-ap/wifi-host-ap`、`build/linux-host-ap/drivers/rtw88.so`；FreeBSD
产物位于 `build/freebsd-host/` 与 `build/freebsd-host-ap/`。`make station` 与
`make ap` 只构建一个角色；`make` 构建两个角色。驱动 `.so` 会放在可执行文件旁的
`drivers/` 中并在运行时加载；`--driver-dir` 或 `WIFI_DRIVER_DIR` 可选择其他目录。

## 运行

```sh
# 只用 station 栈扫描
sudo ./build/linux-host/wifi-host --timeout 12

# station：准备标准 wpa_supplicant.conf
cat > /root/wpa_supplicant.conf <<'CONF'
ctrl_interface=/var/run/wpa_supplicant
update_config=1
driver_param=control=/var/run/wifi-host-control.sock event=/var/run/wifi-host-event.sock eapol=/var/run/wifi-host-eapol.sock
network={
    ssid="<ssid>"
    psk="<passphrase>"
}
CONF
chmod 600 /root/wpa_supplicant.conf

# 终端 1：栈服务
sudo ./build/linux-host/wifi-host --serve --tap uwifi0

# 终端 2：标准 wpa_supplicant
sudo ./build/linux-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf

# 终端 3：通过标准 ctrl_iface 使用 wpa_cli
sudo ./build/linux-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
```

`-i` 名字是逻辑 wpa_supplicant 接口标签，也是 `ctrl_iface` socket 名。host 会把该
标签绑定到其唯一的无线 netdev（`wlan0`），对外可见的 station 接口则是 TAP（默认
`uwifi0`）。`wpa_supplicant` 与 `wpa_cli` 使用相同的接口标签。

driver 上报链路完成后 `wifi-host --serve` 打印 `host: READY tap=uwifi0`；之后需在
主机侧配置 TAP 地址，程序本身不配置 IP。station 与 AP 的文本日志输出到 stderr。
socket 路径、DHCP、地址、进程命名空间与全部选项见
[`host/README.md`](host/README.md)。

标准配置文件也可通过 `wpa_cli` 操作（`list_networks`、`add_network`、
`set_network`、`enable_network`、`save_config` 等）。当前构建未编译 TLS/EAP，因此
不存在相应凭据的处理路径。

## 仓库布局

| 路径 | 内容 |
|---|---|
| `Kconfig`、`configs/` | 主机 profile 选项与两个 defconfig |
| `host/` | 主机入口、TAP 桥、libusb 后端、station 链路服务端、事件回调包装、平台 tick/日志 |
| `ports/posix/` | 栈与主机二进制共用的本仓 POSIX OSAL（`lkpi_os.c`、`lkpi_os.h`） |
| `ports/netdev/` | mac80211 netdev 到主机 TAP 的桥接接缝 |
| `ports/wpa_lkpi/` | 上游 wpa_supplicant 2.12 station 移植：驱动胶水、l2_packet 后端与 Unix socket 客户端 |
| `ports/hostap/` | 上游 hostapd 2.12 的进程内 AP runtime/驱动 |
| `ports/gpl-shim/`、`ports/posix/kpi_types_compat.h` | 本仓的 GPL 构建与类型覆盖层 |
| `linuxkpi/`、`linuxkpi-gpl/` | BSD LinuxKPI 兼容层及其 18 个 GPL used-surface 头 |
| `linux-wireless/` | GPL 无线核心 submodule（`cfg80211`、`mac80211`、头文件闭包）及嵌套的 `drivers/` rtw88 submodule |
| `third-party/` | 独立 wpa_supplicant 2.12 与 hostapd 2.12 git 仓库（submodule）：完整 upstream 历史外加 FreeBSD port 与本地适配提交 |
| `manifests/` | 固定栈特性集、已编译源码表、pin 与固件 hash |
| `tools/` | profile 生成器、静态门、vendor 仓库校验、固件拉取、开发环境与 CI |
| `tests/host/sta-link/` | 带 stub cfg80211 接缝的 Unix-socket station 链路回归 |
| `tests/host/wpa-standard/` | 真实 wpa_supplicant/wpa_cli 对假 host 的标准配置/ctrl_iface 回归 |
| `tests/host/hostap-runtime/` | 带 stub cfg80211 接缝的主机 AP runtime 回归 |
| `docs/` | 架构、构建、配置、测试、许可与来源 |
| `external/firmware/` | 拉取的固件（gitignored） |
| `build/` | 生成的配置、目标文件与二进制（gitignored） |

本树不包含目标镜像构建、板级支持层或嵌入式 OS 路径。LinuxKPI 层、无线栈与主机移植层
就是全部构建内容。

## 测试与门禁

| 命令 | 覆盖内容 | 依赖 |
|---|---|---|
| `make check-static` | 许可边界、文档链接、仓库骨架、vendor 仓库校验、公共语言检查、Kconfig 解析 | 仅 python3 与 git |
| `make check` | 静态门 + 两个主机角色构建 + station 链路、标准 wpa_supplicant/wpa_cli 与主机 AP runtime 回归 | C 编译器、libusb-1.0、make、python3 |
| `tools/ci.sh host` | 与 `make check` 相同的门禁 | 公共 CI |
| `tools/ci.sh full` | 主机门禁 + 固件 pin 校验 | 已预取固件 |
| bench harness | 无线测量 | 硬件与实验网络，在仓外 |

公共 CI 运行 `tools/ci.sh host`；`tools/ci.sh static` 只跑静态门。详见
[`docs/TESTING.md`](docs/TESTING.md)。

## 配置

Profile 的值只来自 `Kconfig` 与 `configs/<profile>.defconfig`；生成的 `config.h`
被构建强制包含。不要把 profile 配置写成命令行宏。导入 Linux 栈的固定特性集单独放在
`manifests/config-mac80211.h`。

station 的运行期路径属于进程选项，不是 profile 值：`wifi-host` 接受
`--control-socket`、`--event-socket` 与 `--eapol-socket`；`wpa_supplicant` 通过标准
`driver_param` 传入对应路径（也支持 `WIFI_HOST_CONTROL_SOCKET`、
`WIFI_HOST_EVENT_SOCKET`、`WIFI_HOST_EAPOL_SOCKET` 环境变量作为兜底）。
`wpa_supplicant.conf` 负责 `ctrl_interface` 与网络配置。详见
[`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) 与 [`host/README.md`](host/README.md)。

## 许可

第一方代码为 BSD-3-Clause（[`LICENSE`](LICENSE)）。链接的 `cfg80211`/`mac80211`
栈为 GPL-2.0，`rtw88` 为 GPL-2.0 OR BSD-3-Clause，因此分发 `wifi-host` 与
`wifi-host-ap` 二进制会承担 GPL-2.0 义务；18 个 used-surface GPL 头位于
`linuxkpi-gpl/`。`wpa_supplicant` 与 `wpa_cli` 链接 BSD-3-Clause 的 wpa_supplicant
树和第一方 station 移植，不链接 GPL 无线栈。完整清单见
[`LICENSES.md`](LICENSES.md) 与 [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md)。

## 文档

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - 分层、libusb 接缝、OSAL 与 station 链路
- [`docs/BUILD.md`](docs/BUILD.md) - 主机构建与运行流程
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig、profile 与生成头文件
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - FreeBSD 目标说明
- [`docs/TESTING.md`](docs/TESTING.md) - 门禁、主机测试与台架证据
- [`docs/RTOS-REMAINDERS.md`](docs/RTOS-REMAINDERS.md) - RTOS 与嵌入式 target 清理记录
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - 导入、vendor 与 submodule 规则
- [`docs/PINS.md`](docs/PINS.md) - 导入与拉取组件的 pin
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - 许可分层
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - 刻意遵守的约束
- [`host/README.md`](host/README.md) - 主机二进制参考
