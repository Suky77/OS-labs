# dns 测试项环境说明

## 现象

`make grade` 的 `nettest: dns` 失败，xv6 输出：

```text
dns: starting
.DNS arecord for pdos.csail.mit.edu. is 198.18.0.215
dns: wrong ip address
```

而 `user/nettest.c` 的 `dns_rep()` 要求 A 记录为 `128.52.129.126`。

## 排查

1. DNS 查询由网卡驱动/协议栈正常发出并正确接收、解析（源 IP、端口、长度均正确）。
2. 在 WSL 中查询 `pdos.csail.mit.edu`：

```text
$ getent hosts pdos.csail.mit.edu
198.18.0.215    pdos.csail.mit.edu
```

3. 直接向 223.5.5.5、1.1.1.1、8.8.8.8 发送 DNS 查询，返回结果均为 `198.18.0.215`：

```text
223.5.5.5 198.18.0.215
1.1.1.1   198.18.0.215
8.8.8.8   198.18.0.215
```

`198.18.0.0/15` 是典型的代理 fake-IP 段。说明本机的 UDP/53 被代理劫持，所有 DNS 服务器都会被替换为 fake-IP；QEMU 的 user-mode 网络通过宿主解析器解析，因此拿到假地址。

## 结论

- 这是**运行环境**问题，不是 OS 网络代码问题：UDP 发送、接收、DNS 报文解析路径均已验证。
- 关闭 VPN/代理后已实测通过：`make grade` 171/171，dns 项 OK，未修改任何代码。

## 复测验证（2026-12-08）

关闭 VPN/代理并重启 WSL 后：

```text
$ getent hosts pdos.csail.mit.edu
128.52.129.126  pdos.csail.mit.edu

$ cd "/mnt/d/OS Finallab/task 2" && make grade
...
nettest: dns: OK
...
Score: 171/171
```

结论：dns 失败是代理 fake-IP 所致；正式测试时需关闭 VPN/代理。日志见 `results/udp/grade-dns-fixed.log`、`grade-audit.log`。

## 复测方法（正常网络）

```bash
cd "/mnt/d/OS Finallab/task 2"
make grade
```

注：上面的 `/mnt/d/OS Finallab/task 2` 是记录当时的项目目录；当前目录为
`/mnt/d/OS Finallab/code/task 2-lxq`。

## 可选的本地绕过（仅用于演示，需自行决定并恢复）

若仅是本机代理 fake-IP 导致，可在明确允许的演示环境中临时添加 hosts 映射（需要 sudo）：

```bash
echo '128.52.129.126 pdos.csail.mit.edu' | sudo tee -a /etc/hosts
make grade
sudo sed -i '/pdos.csail.mit.edu/d' /etc/hosts   # 恢复
```

注意：这是修改系统 DNS 解析结果，**不能作为正式提交的通过证据**；正式结果应在正常网络环境复测。
