# 任务二：扩展操作系统网络能力（xv6 Tulip 驱动与 UDP 接收）

本目录是 MIT 6.1810（xv6-labs-2026）网络实验（`net`）的完整实现与测试材料，
实现了 QEMU `tulip`（DEC 21143）网卡驱动以及基于以太网的 UDP 数据报接收。

- 基线来源：`git clone git://g.csail.mit.edu/xv6-labs-2026 .`，分支 `net`，基线提交 `542385b`（`call unbind()`）
- 当前分支：`net`；`LAB=net`（见 `conf/lab.mk`）
- 工时：`time.txt`（12 小时）
- 原始 xv6 说明文件 `README` 保留未改动，本文件为任务二的项目说明
- 完整实验报告素材见 [`records/task2-report.md`](records/task2-report.md)

## 功能概览

1. **Tulip 网卡驱动**（`kernel/tulip.c`）
   - CSR 寄存器访问（8 字节步长、32 位小端），初始化 TX/RX 描述符环与 DMA 缓冲。
   - 非阻塞发送 `tulip_xmit()`，接收中断 `tulip_intr()`（IRQ 33），支持连续收发与环回绕。
   - TX 环 16 项、RX 环 512 项、RX 单缓冲 2047 字节（可容纳最大以太网帧）。
   - 关闭 TX 完成中断，改为发送前/发送后及接收中断时事件驱动回收已完成 TX 缓冲，避免接收饥饿。
2. **UDP 数据报接收**（`kernel/net.c`）
   - `bind()` / `unbind()` / `recv()` 系统调用：32 个端口槽，每端口 16 条 FIFO 队列。
   - 阻塞等待与唤醒（`sleep_prepare()` → 放锁 → `sleep()` → 重查），避免丢失唤醒。
   - 缓冲区所有权清晰：入队转移；`recv` / `unbind` / 丢弃路径负责 `kfree`，无内存泄漏。
   - `sys_send()` 拒绝超过 TX 描述符上限（2047 字节帧，即 UDP payload 最多 2005 字节）的发送请求，避免静默截断。

## 关键代码位置

| 内容                                                                            | 位置                                                |
| ----------------------------------------------------------------------------- | ------------------------------------------------- |
| 描述符结构、TX/RX 环、`tx_reclaim`、`rx_refill`、`tulip_init`、`tulip_xmit`、`tulip_intr` | `kernel/tulip.c`                                  |
| 端口表与接收队列 `udp_queue`、`udp_lookup`                                             | `kernel/net.c`                                    |
| `sys_bind`、`sys_unbind`、`sys_recv`、`sys_send`                                 | `kernel/net.c`                                    |
| `ip_rx`（IPv4/UDP 解析与入队/丢弃）、`arp_rx`、`net_rx`                                  | `kernel/net.c`                                    |
| `TULIP_IRQ` 中断接入                                                              | `kernel/trap.c`（`devintr()`）、`kernel/memlayout.h` |
| 协议结构与字节序宏                                                                     | `kernel/net.h`                                    |
| 用户态网络测试程序、宿主机测试脚本                                                             | `user/nettest.c`、`nettest.py`                     |
| 评分脚本                                                                          | `grade-lab-net`、`gradelib.py`、`test-xv6.py`       |

## 环境

| 组件     | 版本                                                         |
| ------ | ---------------------------------------------------------- |
| 系统     | WSL2 Ubuntu 24.04（Linux 6.18.58.1-microsoft-standard-WSL2） |
| 模拟器    | QEMU 8.2.2                                                 |
| 交叉编译器  | riscv64-linux-gnu-gcc 13.3.0                               |
| Python | 3.12.3                                                     |

版本信息见 `results/env/versions.txt` 与截图 `results/screenshots/01-env.png`。
历史日志中的路径 `/mnt/d/OS Finallab/task 2` 是原始工作目录；当前目录为
`D:\OS Finallab\code\task 2-lxq`（WSL 下为 `/mnt/d/OS Finallab/code/task 2-lxq`），命令与结果不受影响。

## 构建与复现

在 WSL / Linux 环境中、项目根目录下执行：

```bash
# 一键评分（会自动 make clean 并运行所有测试）
make grade
# 期望输出末尾：Score: 171/171
# 分项：txone、arp_rx、ip_rx、ping0–ping3、dns、free、time 全 OK

# 交互运行 xv6
make qemu
```

> 注意：`dns` 测试项要求本机无 VPN/代理 fake-IP 干扰（否则 `pdos.csail.mit.edu`
> 可能被解析为 `198.18.x.x`）。若该项失败，请先关闭 VPN/代理并重启 WSL 后复测，
> 详见 [`records/dns-env.md`](records/dns-env.md)。这是运行环境问题，与实现无关。

### 手动测试示例（`nettest.py` 与 xv6 内 `nettest` 配合）

```bash
# 先在一个终端启动 QEMU
make qemu
# 再在另一个终端运行宿主机侧脚本（脚本需先于对应的 xv6 命令启动）：
python3 nettest.py txone    # 随后在 xv6 内运行：nettest txone
python3 nettest.py tx32     # 随后在 xv6 内运行：nettest tx32
python3 nettest.py rx       # 随后在 xv6 内运行：nettest rx
python3 nettest.py rx32     # 向 xv6 发送 32 个 UDP 包（驱动层接收测试，无需 xv6 端命令）
python3 nettest.py grade    # 随后在 xv6 内运行：nettest grade
```

## 测试结果与证据

最终结果：**`make grade` 171/171**（全项通过）。主要证据：

| 证据                                                        | 内容                                        |
| --------------------------------------------------------- | ----------------------------------------- |
| `results/udp/grade-audit.log`                             | 最终代码（含审计修复）`make grade` 171/171           |
| `results/udp/grade-dns-fixed.log`、`grade-final-check.log` | 关闭代理后多次 171/171 复核                        |
| `results/tulip/tx32.log`                                  | 连续发送 32/32（`tx: OK`）                      |
| `results/tulip/rx32.log`                                  | 连续接收 32/32 收包点                            |
| `results/udp/rx-user.log`                                 | 用户态接收顺序 `rx: OK`                          |
| `results/udp/flood259-1ms.log`                            | 259 包突发（1ms 间隔）收到 259 个收包点                |
| `results/udp/flood259-ring512.log`                        | 0ms 紧发 259 包仅收到 221 个收包点，用于定位 QEMU 上游缓冲限制 |
| `results/screenshots/`                                    | 01–05 截图：环境、`make grade` 171/171、txone、rx、ping3 |
| `results/env/boot.log`                                    | 基线启动到 xv6 shell                           |

完整日志索引见 [`results/README.md`](results/README.md)。

> 注：`flood259-*.log` 使用的宿主机突发脚本 `udp_flood.py` 未随本目录归档；
> 可用任意 UDP 发送脚本向 QEMU 转发端口（Makefile 中 `FWDPORT1 = id -u % 5000 + 25999`）
> 发送 259 个包复现，`make grade` 中的 `ping3` 也覆盖同类突发场景。

## 已知限制

- 只实现 UDP 接收；不实现 TCP、ICMP、完整 Socket、路由和 DHCP。
- 不校验 IP/UDP 校验和（实验不要求）。
- 最多 32 个端口同时绑定，每端口队列 16 条；队列满时丢弃新到数据报并释放缓冲。
- 单帧发送上限 2047 字节（UDP payload 最多 2005 字节）；超过时 `sys_send()` 返回 -1。
- TX 环满时丢包并释放缓冲，`send()` 仍返回成功（仅极端拥塞路径，`make grade` 未触发）。
- 未调用 `unbind()` 就退出的进程不会自动释放其端口和队列缓冲（测试程序均调用 `unbind()`）。
- RX 环常驻约 2 MB 缓冲。
- `dns` 需在无 fake-IP 代理的网络环境运行（关闭 VPN 后通过）。

## 目录结构

```text
.
├── README.md                 # 本文件（任务二说明）
├── README                    # 上游 xv6 原始 README
├── Makefile / conf/lab.mk    # xv6 构建，LAB=net
├── kernel/                   # xv6 内核；重点：tulip.c、net.c、net.h、trap.c
├── user/                     # 用户程序；重点：nettest.c
├── mkfs/                     # 文件系统镜像工具
├── grade-lab-net             # 任务二评分脚本
├── gradelib.py / test-xv6.py # 评分辅助
├── nettest.py                # 宿主机侧 UDP 测试脚本
├── time.txt                  # 工时（12 小时）
├── records/
│   ├── task2-report.md       # 实验报告素材（功能、原理、实现、测试、问题）
│   └── dns-env.md            # dns 测试项环境问题说明与复测方法
└── results/
    ├── README.md             # 日志与截图索引
    ├── env/                  # 环境版本与基线启动日志
    ├── screenshots/          # 01–05 报告截图
    ├── tulip/                # tx32 / rx32 驱动层测试日志
    └── udp/                  # make grade、rx、突发接收日志
```

构建产物（`*.o`、`*.d`、`kernel/kernel`、`fs.img`、`packets.pcap` 等）由 `.gitignore` 忽略，不随仓库提交。
