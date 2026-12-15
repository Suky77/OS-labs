# os-labs

> 操作系统课程实验合集：xv6 Copy-on-Write、xv6 文件系统（大文件与符号链接）、xv6 网络实验。

## 课程信息

- 课程：操作系统
- 实验平台：xv6-riscv / xv6-labs-2025

## 实验清单

| 目录 | 主题 | 主要内容 | 文档 |
|---|---|---|---|
| `xv6-cow/` | xv6 Copy-on-Write（COW） | 完整 xv6 源码包（`code/xv6-labs-2025.tar.gz`）、修改后的内核文件、`cowtest`、评分脚本与 WSL 构建/评分脚本 | [README](xv6-cow/README.md) · [report](xv6-cow/report.md) |
| `xv6-filesystem/` | xv6 文件系统：大文件与符号链接 | 完整 `xv6-lab9-v1` 源码树、构建/测试脚本（`tools/`） | [README](xv6-filesystem/README.md) · [report](xv6-filesystem/report.md) |
| `xv6-networking/` | xv6 网络实验（`LAB=net`） | 完整源码树、`grade-lab-net`、`nettest.py`、`records/`、`results/` | [README](xv6-networking/README.md) |

## 目录结构

```text
os-labs/
├── xv6-cow/
│   ├── code/                 # 修改后的内核文件、cowtest、grade-lab-cow、time.txt
│   │   └── xv6-labs-2025.tar.gz   # 完整可编译 xv6 源码包
│   ├── scripts/              # 01-安装环境 / 02-解压并编译运行 / 03-一键评分 / 04-环境自检
│   ├── README.md
│   └── report.md             # 完整实验报告
├── xv6-filesystem/
│   ├── xv6-lab9-v1/          # 完整 xv6-riscv 源码树（大文件 + 符号链接）
│   ├── tools/                # build.sh / rebuild_fs.sh / run_xv6.py
│   ├── README.md
│   └── report.md             # 完整实验报告
└── xv6-networking/
    ├── kernel/ user/ mkfs/   # 完整 xv6 源码树
    ├── grade-lab-net
    ├── nettest.py
    ├── records/              # 实验记录
    ├── results/              # 运行结果
    └── README.md
```

## 运行方式

- **xv6-cow**：在 WSL Ubuntu 中按顺序运行 `xv6-cow/scripts/` 下的环境安装、解压编译、一键评分和环境自检脚本；源码包位于 `xv6-cow/code/xv6-labs-2025.tar.gz`。详见 `xv6-cow/README.md`。
- **xv6-filesystem**：在已配置 RISC-V 工具链与 QEMU 的环境中，进入 `xv6-filesystem/` 后运行 `bash tools/build.sh` 构建；运行 `python tools/run_xv6.py quick` 或 `full` 执行自动化测试。详见 `xv6-filesystem/README.md`。
- **xv6-networking**：实验环境与运行方式见 `xv6-networking/README.md`。

RISC-V 交叉工具链、QEMU 与便携 MSYS2 工具链体积较大，未纳入版本库，需要按各目录说明自行安装或配置。

## 技术栈

C · RISC-V xv6 · QEMU · MSYS2 / WSL（构建工具链）

## 数据与产物

- 便携工具链（如 `xv6-filesystem/tools/msys64/`）未入库
- xv6 编译产物（`.o`、`.d`、`.asm`、`.sym`、`.img` 等）与测试日志未入库
- `xv6-cow/code/xv6-labs-2025.tar.gz` 作为完整源码包保留在仓库中（`.gitignore` 中已设置例外）
