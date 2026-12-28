# wifi-stack（主机用户态）

在普通用户态进程中运行真实的 Linux 无线栈。`cfg80211`、`mac80211` 与 `rtw88` USB
驱动编译在一个精简的 BSD LinuxKPI 兼容层上，底层使用本仓维护的 POSIX OSAL，通过
libusb 驱动 RTL8822BU 或 RTL8821CU 网卡，并以 TAP 接口接入主机网络栈。station
使用上游 wpa_supplicant 2.12，AP 使用上游 hostapd 2.12，两者与无线栈运行在同一进程内。

仓库保留历史目录名。构建只面向主机用户态：真实协议栈不进入内核，内核只能看到 TAP
接口。

## 这是什么

```text
主机网络栈（Linux 或 FreeBSD；DHCP、ARP、IP、ping）
        |
    TAP uwifi0                         host/tap_netdev.c
        |  以太网帧
ports/netdev/lkpinetif.c               EAPOL 分流 + 发送入口
        |
    STA：wpa_supplicant 2.12           AP：hostapd 2.12
         ports/wpa_lkpi/                    ports/hostap/
        |  cfg80211/nl80211、密钥、扫描、关联
        +----------------------------------+
        |
cfg80211 + mac80211 + rtw88            GPL-2.0
        |
LinuxKPI + POSIX OSAL（lkpi_os）       BSD-3-Clause
        |
libusb 后端（host/usb_libusb.c）       BSD-3-Clause
        |
RTL8822BU / RTL8821CU USB 网卡
```

station 与 AP 二进制由同一批目标文件构建。扫描模式通过 cfg80211 自身的 nl80211
handler 链注入扫描；连接模式启动进程内的 wpa_supplicant station；AP 模式启动进程内的
hostapd AP MLME。主机支持 RTL8822BU（`0bda:b82c`）与 RTL8821CU（`0bda:c820`，初始
为 `0bda:1a2b` ZeroCD 模式）；设备在运行时选择。

## 状态

- 两个主机角色均可构建并链接：`wifi-host`（station）与 `wifi-host-ap`（AP）。
- 主机 AP runtime 回归测试（`tests/host/hostap-runtime`）在 stub cfg80211 层上通过。
- station 已切换到上游 wpa_supplicant 2.12，AP 已切换到上游 hostapd 2.12。
  station 移植已在 FreeBSD 15.1 上使用 RTL8822BU 完成 2.4 GHz / 5 GHz 真机
  验证；AP 移植目前只有 host runtime 回归，尚无真机记录。此前的台架入网与
  吞吐测量来自上一代 station 移植。
- 进程内 `wlan0` 不是内核 net_device。Linux 与 FreeBSD 只看到 TAP 接口；没有内核
  generic-netlink socket 或 `iw` 集成。
- 选项与当前限制见 [`host/README.md`](host/README.md)，FreeBSD 目标见
  [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md)。

## 依赖

- Linux x86_64 或 FreeBSD amd64，具备 C 编译器、GNU make、`python3`、
  `pkg-config` 与 libusb-1.0 开发文件。
- Linux 使用 `make`；FreeBSD 使用 `gmake`。
- 连接与 AP 模式需要 TUN/TAP 设备及配置权限。Linux 使用 `/dev/net/tun`；
  FreeBSD 使用瞬态 `/dev/tap` 设备。
- 运行真实网卡需要 `tools/fetch-firmware.sh` 按固定 hash 拉取的 `rtw88` 固件，
  固件不入库。

## 快速开始

```sh
git clone https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

`setup-dev.sh` 检查主机工具链与 libusb，拉取固件并构建两个角色；在 FreeBSD 上选择
`gmake`。手动步骤：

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
| `host-sta` | station | `wifi-host` | 2 | big (128/64/64) |
| `host-ap` | AP | `wifi-host-ap` | 2 | big (128/64/64) |

Linux 产物为 `build/linux-host/wifi-host` 与
`build/linux-host-ap/wifi-host-ap`；FreeBSD 产物位于 `build/freebsd-host/` 与
`build/freebsd-host-ap/`。`make station` 与 `make ap` 只构建一个角色；`make` 构建
两个角色。

## 运行

```sh
sudo ./build/linux-host/wifi-host --timeout 12           # 扫描
sudo ./build/linux-host/wifi-host --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0                # station
sudo ./build/linux-host-ap/wifi-host-ap --open --ssid hostap-test --freq 2432
sudo ./build/linux-host-ap/wifi-host-ap --ssid hostap-test \
    --psk-file ~/.hostap-psk --freq 2432                 # WPA2 AP
```

入网后需在主机侧启用 TAP 并配置地址；程序本身不配置 IP。station 与 AP 的文本日志
输出到 stderr。DHCP、地址、进程命名空间与全部选项见
[`host/README.md`](host/README.md)。

## 仓库布局

| 路径 | 内容 |
|---|---|
| `Kconfig`、`configs/` | 主机 profile 选项与两个 defconfig |
| `host/` | 主机入口、TAP 桥、libusb 后端、测试桥、平台 tick/日志 |
| `ports/posix/` | 栈与主机二进制共用的本仓 POSIX OSAL（`lkpi_os.c`、`lkpi_os.h`） |
| `ports/netdev/` | mac80211 netdev 到主机 TAP 的桥接接缝 |
| `ports/wpa_lkpi/` | 上游 wpa_supplicant 2.12 的进程内 station 驱动/runtime/事件循环 |
| `ports/hostap/` | 上游 hostapd 2.12 的进程内 AP runtime/驱动 |
| `ports/gpl-shim/`、`ports/posix/kpi_types_compat.h` | 本仓的 GPL 构建与类型覆盖层 |
| `linuxkpi/`、`linuxkpi-gpl/` | BSD LinuxKPI 兼容层及其 18 个 GPL used-surface 头 |
| `linux-wireless/` | GPL `cfg80211`、`mac80211`、`rtw88` 源码与头文件闭包 |
| `third-party/` | 上游 wpa_supplicant 2.12 与 hostapd 2.12 树：FreeBSD port 源码加本地驱动注册补丁 |
| `manifests/` | 固定栈特性集、已编译源码表、pin 与固件 hash |
| `tools/` | profile 生成器、静态门、vendor 树校验、固件拉取、开发环境与 CI |
| `tests/host/hostap-runtime/` | 带 stub cfg80211 接缝的主机 AP runtime 回归 |
| `docs/` | 架构、构建、配置、测试、许可与来源 |
| `external/firmware/` | 拉取的固件（gitignored） |
| `build/` | 生成的配置、目标文件与二进制（gitignored） |

本树不包含目标镜像构建、板级支持层或嵌入式 OS 路径。LinuxKPI 层、无线栈与主机移植层
就是全部构建内容。

## 测试与门禁

| 命令 | 覆盖内容 | 依赖 |
|---|---|---|
| `make check-static` | 许可边界、文档链接、仓库骨架、vendor 树校验、公共语言检查、Kconfig 解析 | 仅 python3 与 git |
| `make check` | 静态门 + 两个主机角色构建 + 主机 AP runtime 回归 | C 编译器、libusb-1.0、make |
| `tools/ci.sh host` | 与 `make check` 相同的门禁 | 公共 CI |
| `tools/ci.sh full` | 主机门禁 + 固件 pin 校验 | 已预取固件 |
| bench harness | 无线测量 | 硬件与实验网络，在仓外 |

公共 CI 运行 `tools/ci.sh host`；`tools/ci.sh static` 只跑静态门。详见
[`docs/TESTING.md`](docs/TESTING.md)。

## 配置

Profile 的值只来自 `Kconfig` 与 `configs/<profile>.defconfig`；生成的 `config.h`
被构建强制包含。不要把 profile 配置写成命令行宏。导入 Linux 栈的固定特性集单独放在
`manifests/config-mac80211.h`。详见
[`docs/CONFIGURATION.md`](docs/CONFIGURATION.md)。

## 许可

第一方代码为 BSD-3-Clause（[`LICENSE`](LICENSE)）。链接的 `cfg80211`/`mac80211`
栈为 GPL-2.0，`rtw88` 为 GPL-2.0 OR BSD-3-Clause，因此分发二进制会承担 GPL-2.0
义务；18 个 used-surface GPL 头位于 `linuxkpi-gpl/`。完整清单见
[`LICENSES.md`](LICENSES.md) 与
[`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md)。

## 文档

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - 主机分层、libusb 接缝与 OSAL
- [`docs/BUILD.md`](docs/BUILD.md) - 主机构建与运行流程
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig、profile 与生成头文件
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - FreeBSD 目标说明
- [`docs/TESTING.md`](docs/TESTING.md) - 门禁、主机测试与台架证据
- [`docs/RTOS-REMAINDERS.md`](docs/RTOS-REMAINDERS.md) - RTOS 与嵌入式 target 清理记录
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - 导入、vendor 与补丁树规则
- [`docs/PINS.md`](docs/PINS.md) - 导入与拉取组件的 pin
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - 许可分层
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - 刻意遵守的约束
- [`host/README.md`](host/README.md) - 主机二进制参考
