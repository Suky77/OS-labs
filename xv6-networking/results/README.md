# 任务二测试日志索引

| 文件 | 运行方式 | 证明内容 |
|---|---|---|
| `env/versions.txt` | 环境查询 | WSL2 / QEMU 8.2.2 / GCC 13.3.0 / Python 3.12.3 |
| `env/boot.log` | `make qemu` | 基线启动到 xv6 shell |
| `tulip/tx32.log` | `nettest.py tx32` + `nettest tx32` | 连续发送 32/32 |
| `tulip/rx32.log` | `nettest.py rx32` | 连续接收 32 个包 |
| `udp/grade-dns-fixed.log` | `make grade`（关闭 VPN/代理后） | **171/171，全项通过** |
| `udp/grade-final-check.log` | `make grade` | 最终核查 171/171 |
| `udp/grade-audit.log` | `make grade`（审计修复后） | 171/171，确认无回归 |
| `udp/rx-user.log` | `nettest.py rx` + `nettest rx` | 用户态接收顺序 `rx: OK` |
| `udp/flood259-1ms.log` | 259 包、1ms 间隔 | xv6 收到 259 个收包点（259/259）；收齐后测试脚本等待 shell 提示符超时退出 |
| `udp/flood259-ring512.log` | 259 包、0ms | xv6 收到 221 个收包点，用于定位 QEMU/主机上游缓冲上限（非驱动环） |

截图（`results/screenshots/`）：

| 文件 | 内容 |
|---|---|
| `01-env.png` | 工具链版本（QEMU 8.2.2 / GCC 13.3.0 / Python 3.12.3） |
| `02-grade.png` | `make grade` 171/171（含 dns OK、free OK、time OK） |
| `03-txone.png` | txone：主机 `txone: OK` |
| `04-rx.png` | rx：`arp_rx`/`ip_rx`、收包点、`rx: OK` |
| `05-ping3.png` | ping3：大量收包点、`ping3: OK`（阻塞/唤醒与满队列路径） |

说明：

- 合并中断方案的对比日志、关闭代理前的 161/171 日志已在清理时删除，结论保留在 `records/task2-report.md` 中；最终证据以上表为准。
- Tulip 阶段的中途评分日志（`tulip/grade-part1.log`、`grade-part1-xv6.out`，当时 UDP 尚未实现）已删除，最终全量证据由 `udp/grade-*.log` 覆盖。
- `udp/flood259-*.log` 由宿主机脚本 `udp_flood.py` 生成（该辅助脚本未随本目录归档）；接收包数以 xv6 中 `ip_rx` 打印的 `.` 个数为准。
