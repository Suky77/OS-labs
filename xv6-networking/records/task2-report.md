# 任务二：扩展操作系统网络能力——实现与测试记录

本文件是实验报告素材：功能目标、原理、设计与实现、代码位置、测试结果、问题与解决、截图清单。

## 1. 功能目标

1. Tulip（DEC 21143）网卡驱动：初始化、TX/RX 描述符环与 DMA 缓冲、发送、接收中断、连续收发与环回绕。
2. UDP 数据报接收：解析、端口绑定/解绑、每端口接收队列、阻塞等待与唤醒、缓冲区所有权管理。

## 2. 原理要点

- CSR：16 个寄存器，每个占 8 字节、32 位小端访问。CSR3/CSR4 写 TX/RX 环基址；CSR6 置 `MBO(bit25)|ST|PR|SR` 启动收发；CSR7 使能中断；CSR1 触发发送；CSR2 恢复接收；CSR5 写 1 清除状态。
- 描述符：4×uint32（status/control/addr/addr2）。TX 用 TDES1 的 `FS|LS|size`，末项 `TER` 回绕；RX 用 RDES0 的 `OWN/FS/LS/FL`，末项 `RER` 回绕。
- DMA：缓冲区由 `kalloc()` 分配；xv6 内核恒等映射，虚拟地址可直接作为设备物理地址。
- 所有权：TX 描述符 OWN 被网卡清除后才能 `kfree`；RX 收包后 `net_rx()` 交给协议栈，IP 分支不释放，由 `ip_rx()` 决定入队或丢弃，最终由 `recv`/`unbind` 释放。

## 3. 设计与实现

| 内容 | 代码位置 | 说明 |
|---|---|---|
| 描述符结构与环 | `kernel/tulip.c`：`struct desc`、`tx_ring[16]`、`rx_ring[512]` | 16 字节对齐；RX 每项 kalloc 2047B 缓冲（可容纳完整以太网帧） |
| 发送 | `kernel/tulip.c`：`tulip_xmit()` | 非阻塞：选空闲描述符、填 `FS|LS|长度`、置 OWN、写 CSR1；环满丢包并释放；发送前/后回收已完成缓冲 |
| 接收 | `kernel/tulip.c`：`tulip_intr()`、`rx_refill()` | IRQ 33：清 CSR5 → 扫描整个 RX 环 → 先补新缓冲再交 `net_rx` → 写 CSR2=1 |
| 初始化 | `kernel/tulip.c`：`tulip_init()` | 分配 512 个 RX 缓冲；写 CSR3/4、CSR7=`RIM|NIM`、CSR6 |
| 中断接入 | `kernel/trap.c`：`devintr()`；`kernel/defs.h` | 识别 `TULIP_IRQ=33`，调用 `tulip_intr()` |
| UDP 解析 | `kernel/net.c`：`ip_rx()` | 校验版本/首部长度/IP 长度/UDP 长度，解析源 IP、源/目的端口并转主机序；未绑定或队列满则丢弃并 `kfree` |
| 端口表与队列 | `kernel/net.c`：`udp_queue`、`udp_lookup()` | 32 个端口槽，每端口 16 条 FIFO |
| 绑定/解绑 | `kernel/net.c`：`sys_bind()`、`sys_unbind()` | 拒绝非法/重复端口；解绑清空并释放所有未读缓冲，`wakeup` 等待者 |
| 接收 | `kernel/net.c`：`sys_recv()` | `sleep_prepare`→放锁→`sleep`→重查；复制源 IP/端口/Payload 到用户空间，释放缓冲 |

关键策略：

- **RX 环 512、单缓冲 2047**：ping3 的 259 包突发会瞬时超过小环容量；2047 使最大以太网帧也落在单描述符内。
- **不启用 TX 完成中断**：实测每包一次完成中断会挤占接收，ping3 只处理约 71 包后阻塞；改为发送前、发送后以及每次接收中断时回收已完成 TX 缓冲。尝试过每 16/64 包一次的合并中断方案，两组各出现一次不稳定（ping3 超时 / 整体超时），故保留当前方案；回退后复测 171/171。
- **锁**：`txlock` 保护发送环；`rxlock` 保护接收环；`netlock` 保护端口表与队列。中断处理中在持有 `rxlock` 时调用 `net_rx`，而 `arp_rx` 可能回调 `tulip_xmit` 并获取 `txlock`；因此 `tulip_intr` 先释放 `txlock` 再进入 `rxlock` 临界区，锁顺序固定为 `rxlock` → `txlock`，发送路径也不会反向获取 `rxlock`，不会形成死锁。
- **队列满策略**：丢弃新到数据报并释放缓冲，保证每端口队列有界（16 条），端口间互不影响。

## 4. 测试方法与结果

环境：WSL2 Ubuntu 24.04；QEMU 8.2.2；riscv64-linux-gnu-gcc 13.3.0（见 `results/env/versions.txt`）。

| 测试 | 命令 | 结果 | 日志 |
|---|---|---|---|
| 全量评分 | `make grade`（关闭代理后） | **171/171**；txone、arp_rx、ip_rx、ping0–ping3、dns、free、time 全 OK | `results/udp/grade-dns-fixed.log`、`grade-final-check.log`、`grade-audit.log` |
| 连续发送 | 宿主机 `python3 nettest.py tx32` + xv6 `nettest tx32` | 主机收到 32/32（`tx: OK`） | `results/tulip/tx32.log` |
| 连续接收（驱动层） | 宿主机 `python3 nettest.py rx32` | 32/32 收包点 | `results/tulip/rx32.log` |
| 用户态接收顺序 | 宿主机 `python3 nettest.py rx` + xv6 `nettest rx` | `rx: OK` | `results/udp/rx-user.log` |
| 突发接收 | 宿主机紧发 259 包（1ms 间隔） | 收到 259 个收包点（259/259；脚本收齐后等待提示符超时退出） | `results/udp/flood259-1ms.log` |

关于 dns：曾因本机代理 fake-IP 把 `pdos.csail.mit.edu` 解析为 `198.18.0.215` 而失败；关闭 VPN/代理后恢复正常解析 `128.52.129.126`，dns 项通过，全量 171/171。详见 `records/dns-env.md`。

## 5. 问题与解决

1. **项目路径含空格**导致 `-ffile-prefix-map` 参数被拆分：Makefile 中给 `$(CURDIR)` 加引号。
2. **测试脚本 CRLF** 导致 shebang 失败：统一 LF，并加 `.gitattributes`。
3. **RX 突发丢包 / ping3 阻塞**：定位到 QEMU 用户态网络的上游缓冲对突发速率敏感；RX 环扩大并优化中断处理路径。0ms 紧发 259 包仅收到 221 个收包点，约 38 包在上游被丢（`flood259-ring512.log`），1ms 间隔全部收齐，说明驱动环不再是瓶颈。
4. **TX 完成中断导致接收饥饿**：关闭 TX 完成中断，改为事件驱动的缓冲回收；合并中断（每 16/64 包）实测仍各有一次不稳定，未采用。
5. **dns 环境问题**：代理 fake-IP 导致解析错误；关闭 VPN/代理后已通过（171/171），见 `records/dns-env.md`。
6. **time 项**：`time.txt` 已填 12 小时。

## 6. 已知限制

- 只实现 UDP 接收；不实现 TCP、ICMP、完整 Socket、路由和 DHCP。
- 不校验 IP/UDP 校验和（实验不要求）。
- 最多 32 个端口同时绑定，每端口队列 16 条；队列满丢弃新包。
- 单帧发送上限 2047 字节（TX 描述符长度位宽），即 UDP payload 最多 2005 字节（2047 − 14 − 20 − 8）；超过时 `sys_send` 返回 -1，避免静默截断。
- TX 环满时丢包并释放缓冲，但 `send` 仍返回成功（仅极端拥塞路径，`make grade` 未触发）。
- 未调用 `unbind` 就退出的进程不会自动释放其端口和队列缓冲（测试程序均调用 `unbind`）。
- RX 环常驻约 2MB 缓冲。
- dns 需无 fake-IP 代理的网络；关闭 VPN 后通过。

## 7. 报告截图（已归档）

| 文件 | 内容 |
|---|---|
| `results/screenshots/01-env.png` | QEMU 8.2.2、GCC 13.3.0、Python 3.12.3 版本 |
| `results/screenshots/02-grade.png` | `make grade` 171/171；包含各测试 OK、`dns: OK`、`free: OK`、`time: OK` |
| `results/screenshots/03-txone.png` | 主机 `txone: OK` 与 xv6 发送输出 |
| `results/screenshots/04-rx.png` | `arp_rx`/`ip_rx`、收包点、`rx: OK` |
| `results/screenshots/05-ping3.png` | 大量收包点与 `ping3: OK`（阻塞/唤醒、满队列路径） |

截图已归档于 `results/screenshots/`；完整复现步骤见项目根目录 `README.md`。dns 需在无 fake-IP 代理的网络运行，见 `records/dns-env.md`。
