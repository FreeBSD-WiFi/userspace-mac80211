# wifi-stack-rtos

在 FreeRTOS 上运行 Linux 无线栈：真实的 `cfg80211`/`mac80211` 与 `rtw88` 驱动，编译在一个
精简的 BSD LinuxKPI 兼容层上，通过 libusb 接口驱动 RK3568 板上的 USB RTL8822BU；
另有可选的 SDIO RTL8189FTV（树内 `rtl8189fs` FullMAC）线，复用同一套 `cfg80211`。

本仓是无线电栈这一半，构建自包含：GPL 无线栈与驱动收在仓内 `linux-wireless/`，BSD
LinuxKPI 兼容层及其 18 个 GPL used-surface 头在 `linuxkpi/`、`linuxkpi-gpl/`。构建不再
读取 Linux 内核源码树，只有固件 blob 仍按 hash 拉取（gitignored）。板级 BSP、USB 主机
控制器移植与上游 CherryUSB 检出在同级的 BSP 仓。

## 这是什么

```
GPL 组件（仓内 linux-wireless/ 维护）
  cfg80211 + mac80211 + rtw88
        | Linux 内核 API
BSD LinuxKPI 兼容层（仓内 linuxkpi/ 维护）
  core/netdev/skb + USB engine
        | lkpi_usb_be_ops   <- 本仓拥有的稳定接缝
本仓（BSD-3-Clause）
  ports/libusb            libusb 后端与 USB class hook
  ports/netdev            mac80211 netdev -> lwIP netif 桥
  apps/                   一个镜像一个用例（probe/scan/join/throughput）
        | libusb API
BSP 仓（Apache-2.0）
  CherryUSB -> DWC3 xHCI / EHCI
```

第二个后端 `ports/usb-cherryusb` 直接驱动同一个接缝（走 CherryUSB），用于 A/B 对照，
不是主力线。

## 状态

在参考台架上实测（RK3568 E4AP5G1-ITX，RTL8822BU `0bda:b82c`，5 GHz AP）。完整串口记录
留在仓外；[`docs/CONSOLE-EVIDENCE.md`](docs/CONSOLE-EVIDENCE.md) 有锚点摘录。

| 镜像 | 器件 | 状态 | 实测 |
|---|---|---|---|
| `rk3568-8822bu-tput`（libusb） | RTL8822BU | station 起链、WPA2-PSK、两个 360 s TCP 窗 | 稳定性轮里的干净 360/360 boot：下行 42.1-45.6、上行 27.0-30.7 Mbit/s、无 fatal；最好干净交付 boot 下行 76.4 = 同日 Linux 真值（85.7）的 89.2% |
| `rk3568-8822bu-tput-chu`（direct） | RTL8822BU | 同一用例，A/B 后端 | 下行 48.0/50.0、上行 31.0/30.8 Mbit/s |
| `rk3568-8822bu-join` | RTL8822BU | scan、WPA2 入网、netif、ping | 2/2 干净 boot |
| `rk3568-8822bu-scan` | RTL8822BU | 固件、efuse/MAC、芯片初始化、扫描 | 2/2 干净 boot |
| `rk3568-8822bu-fullscan` | RTL8822BU | 全信道扫描 | 一次扫描 41/43 个 BSS；2/2 干净 boot |
| `rk3568-8189fs-tput`（SDIO，诊断） | RTL8189FTV | 2.4 GHz/HT20 WPA2 station，六个 30 s TCP 窗 | 2/2 干净：下行 38.83/39.16 Mbit/s = 同日 Linux 真值（43.1）的 90.1/90.9%；上行 19.36/18.60 = 真值的 48.1-50.0%（上行只报告、不设门限）；无 stall、两端差 <0.001% |
| `rk3568-8189fs-ap` / `-ap-wpa2`（SDIO，诊断） | RTL8189FTV | 2.4 GHz/ch5 HT20 open 与加密 WPA2-PSK/CCMP AP（vendor FullMAC AP MLME + hostapd seam） | open/WPA2 两种镜像 A1-A3 各 2/2：beacon/SSID、关联、WPA2 4-way（PTK/GTK、EAPOL）、双向 ARP、客户端与板端 ping 20/20；客户端 `wpa_state=COMPLETED`；未改 vendor/hostapd 源码 |
| `rk3568-8189fs-ap-tput` / `-ap-wpa2-tput`（SDIO，诊断） | RTL8189FTV | 2.4 GHz/ch5 HT20 AP 吞吐，六个 30 s TCP 窗（AP→client 与 client→AP） | 加密 WPA2 镜像 2/2 干净：AP→client 中位 14.54/15.96 Mbit/s，client→AP 36.11/36.32 Mbit/s；open 镜像仅 1/2 干净（第二 boot 在 phase 2 后不完整）；AP→client ≥10 Mbit/s 在干净 boot 上成立；无同日 Linux AP 真值，比值门 OPEN；30 min AP soak 未跑 |

已知限制：RTL8189FTV AP 吞吐镜像目前没有同日 Linux AP 真值（比值门 OPEN，不是通过），且
open 镜像只有 1/2（WPA2 镜像 2/2）；30 min AP soak 未跑；本轮未改 vendor 驱动或 hostapd
源码。另有：AP 偶尔不对 RTL8822BU 客户端做下行聚合（吞吐轮记录到的 AP/驱动侧行为），出现时
下行停在 42-45 Mbit/s；吞吐镜像仍通过它的验收窗，数字按实测报告。

## 支持的配置

一个镜像 = 一个 profile = `configs/` 下一个 defconfig。生成好的
[`docs/PROFILE-MAP.md`](docs/PROFILE-MAP.md) 列出全部 profile、后端、用例，以及它属于
第一方（进 CI 矩阵）还是诊断（按需）。

```sh
./make.rtos list
```

## 快速开始

前置：

- `PATH` 上有 `aarch64-none-elf-gcc` 工具链；
- BSP 仓检出在本仓同级（或用 `BSP=<dir>` 指定）；
- 固件 blob：`tools/fetch-firmware.sh`（无线栈与 LinuxKPI 层均在仓内）；
- join/throughput 镜像需要 station 口令文件：`build/sta_psk`（0600）或
  `STA_PSK_FILE=<path>`。它是构建输入，永不入库。

```sh
./make.rtos list
./make.rtos image PROFILE=rk3568-8822bu-tput     # build/rtos.bin（含身份清单）
./make.rtos check PROFILE=rk3568-8822bu-tput     # 全量门 + 镜像门
```

镜像是 flat bin，装载地址 `0xa000000`，用 `go` 进入。串口第一行是镜像指纹：带 profile 名与
配置 hash（`wifi=<profile>+<hash>`），所以任何一份串口记录都能说清是哪个配置产生的字节。
传输/烧写步骤与台架相关，见 [`docs/BUILD.md`](docs/BUILD.md)。

## 主机用户态端口

同一套仓内无线栈也可以作为 Linux x86_64 或 FreeBSD amd64 用户态进程运行：
进程内是真实的 `cfg80211`/`mac80211`/`rtw88`，通过 libusb 接管 RTL8822BU
或 RTL8821CU。扫描路径保持不变；连接模式下由仓内导入的 NXP
wpa_supplicant STA 端口完成 WPA2-PSK 关联与四次握手，再用 TAP 接口把站点
接入主机网络栈，供 DHCP、ARP、IP 和 ping 使用：

```sh
make -C host -j"$(nproc)"
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0
```

在 FreeBSD 15.1/amd64 上，同一套源码用
`gmake -C host -j"$(sysctl -n hw.ncpu)"` 构建出
`build/freebsd-host/wifi-host`；TAP 侧
使用瞬态的 `/dev/tap` clone，而不是 `/dev/net/tun`。FreeBSD 目标的状态与
仍需完成的验证项见 [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md)。

进程内的 `wlan0` 仍不是内核 `net_device`，也没有标准的
`iw`/`wpa_supplicant` 控制接口；内核看到的是 TAP 数据接口。硬件归属、固件
路径、TAP 与网络命名空间配置、DHCP/ping 示例、选项和当前限制见
[`host/README.md`](host/README.md)。

## 仓库布局

```
Kconfig                      配置树（唯一选值的地方）
configs/                     一个 profile 一个 defconfig + 旧旋钮冻结表与 profile 索引
make.rtos                    单入口：list/config/menuconfig/image/check/...
Makefile                     内层构建：KPI、GPL、应用、链接
docs/                        架构、构建、配置、测试、边界与策略
ports/                       第一方适配：libusb、netdev、FreeRTOS 胶水、A/B 后端
host/                        Linux x86_64 用户态端口（见 host/README.md）
apps/                        一个用例一个目录；共享 station 起链在 wifi-join/
tests/host/                  host 侧回归（supplicant 密码学/4-way、libusb 后端）
manifests/                   源码 pin、固定栈特性集、closure 白名单、固件 hash
linuxkpi/                    仓内维护的 BSD LinuxKPI 兼容层
linuxkpi-gpl/                它的 18 个 GPL used-surface 头（GPL-2.0，见 COPYING）
linux-wireless/              仓内 GPL cfg80211/mac80211/rtw88 源码与头文件闭包
tools/                       fetch/校验/打补丁/closure/镜像门、生成器与检查器
external/                    仅拉取的固件（gitignored，永不提交）
```

## 配置

`Kconfig` 与 `configs/*.defconfig` 是唯一配置源。编译/链接命令行出现 `-D` 宏就是缺陷：
生成的 `build/config/<profile>/generated/config.h` 被强制包含，`tools/check-no-d.sh` 拒绝
另一条路。BSP 只接收它需要的少量握手值（后端、内存几何、测量开关）。

```sh
./make.rtos menuconfig PROFILE=<profile>   # 编辑一个 profile
./make.rtos savedefconfig PROFILE=<profile>
```

符号分组、生成文件、加 profile/加符号的规则见 [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md)。

## 测试

| 命令 | 覆盖什么 | 需要 |
|---|---|---|
| `./make.rtos check-static` | 配置重生、许可边界、no-D 规则、文档门、profile 表 | 只要 python3 |
| `./make.rtos check` | 上述 + closure（undefined 白名单）+ host 测试 + 已构建镜像的门 | BSP、固件、工具链 |
| `tools/ci.sh full` | 第一方 profile 的干净构建矩阵、镜像门、复现性 | 实验室 |
| bench harness | 板上测量 | 台架，在仓外 |

公开 CI 跑 `./make.rtos check-static`。完整构建与任何板上数字都在实验室侧：BSP、固件
与 station 口令不在本仓。见 [`docs/TESTING.md`](docs/TESTING.md)。

## 许可

第一方代码 BSD-3-Clause（[`LICENSE`](LICENSE)）。[`LICENSES.md`](LICENSES.md) 逐项列出
每个单元、导入组件与其许可。GPL 无线栈与驱动收在 `linux-wireless/`，最终镜像因此带
GPL-2.0 义务。仓内 GPL 文件只允许在 `linux-wireless/` 与 `linuxkpi-gpl/` 的 18 个
used-surface 头；`linuxkpi/` 的 BSD 兼容层不是 GPL。

## 文档

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) - 分层、libusb 接缝契约、两个后端
- [`docs/FREEBSD-PORT.md`](docs/FREEBSD-PORT.md) - userspace mac80211 在 FreeBSD 上的实现、验证状态与剩余门禁
- [`docs/BUILD.md`](docs/BUILD.md) - 工具链、仓内输入与固件、构建与运行一个镜像
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) - Kconfig、defconfig、生成文件、no-D 规则
- [`docs/PROFILE-MAP.md`](docs/PROFILE-MAP.md) - 生成的 profile 表
- [`docs/TESTING.md`](docs/TESTING.md) - host 测试、门、只有台架能回答的问题
- [`docs/PATCH-POLICY.md`](docs/PATCH-POLICY.md) - 外部 pin、补丁系列、校验
- [`docs/LICENSE-BOUNDARY.md`](docs/LICENSE-BOUNDARY.md) - 逐层许可表与门
- [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md) - 本仓刻意不做的事
- [`docs/PINS.md`](docs/PINS.md) - 每个 pin 与落点
- [`docs/CONSOLE-EVIDENCE.md`](docs/CONSOLE-EVIDENCE.md) - 精选串口锚点
- [`docs/LOGGING.md`](docs/LOGGING.md) - 串口行格式、等级与打印点盘点
- [`docs/HISTORY.md`](docs/HISTORY.md) - 树为什么是现在这个形状
- [`docs/ARCHIVE-ARMS.md`](docs/ARCHIVE-ARMS.md) - 历史构建开关与今天的映射

## 参与

先读 [`CONTRIBUTING.md`](CONTRIBUTING.md)。一句话：一次一个 profile，命令行不放 `-D`，
不提交厂商二进制；仓内 GPL 只允许在 `linux-wireless/` 与 `linuxkpi-gpl/`，改动须带许可
与来源说明。提交前缀用 `wifi:`、`docs:`、`runs:` 或 `skills:`。
