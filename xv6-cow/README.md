# xv6-cow — xv6 写时复制（Copy-on-Write）

> 目标代码为 xv6-labs-2025，实验分支 `LAB=cow`。

## 实验内容

- **COW fork**：`kernel/vm.c` 的 `uvmcopy()` 不再复制物理页，而是让父子进程共享物理页并递增引用计数；
  对用户可写页（`PTE_U | PTE_W`）清除 `PTE_W` 并加上自定义标志 `PTE_COW`（`kernel/riscv.h`）。
- **缺页处理**：`kernel/trap.c` 把读/写缺页交给 `vmfault()`；写缺页时分配新页、拷贝原页内容、
  恢复 `PTE_W`、清除 `PTE_COW` 并递减旧页引用计数，读缺页直接返回共享物理页。该路径同时支持
  lazy allocation（`sbrk` 只增加 `sz`，缺页时按需分配）和栈 guard page 保护。
- **引用计数**：`kernel/kalloc.c` 为每个物理页维护引用计数，提供 `kref_inc()` / `kref_dec()`；
  `kfree()` 仅在引用计数归零时把页放回空闲链表，并对引用计数下溢、`kref_inc` 未分配页等情况 panic。
- **内核拷贝路径**：`copyout()` 遇到 COW 页先私有化，并检查 `PTE_U`、`PTE_W`；`copyin()` /
  `copyinstr()` 对未映射页调用 `vmfault()` 按需分配。
- **可观测性**：`defs.h` / `kalloc.c` 定义 `struct cowinfo` 与 `cowstats_print()`，并由
  `proc.c` 的 `procdump()` 调用；在 xv6 中按 Ctrl-P 时打印共享页数、COW 写缺页次数等运行时统计。
- **测试与评分**：`user/cowtest.c` 为官方 COW 测试（`simple`、`three`、`file`、`forkfork`），
  `grade-lab-cow` 为官方评分脚本（总分 130 分，含 `usertests -q` 与 `time`）。

完整实验报告见本目录 `report.md`；已有实验记录记载该版本通过
`make LAB=cow grade`，得分 **130/130**；本目录未重新编译复测。

## 目录结构

```text
xv6-cow/
├── code/
│   ├── xv6-labs-2025.tar.gz   # 完整可编译 xv6 源码树（已包含本实验修改）
│   ├── kernel/
│   │   ├── defs.h       # cowinfo 声明、kref_inc/kref_dec 原型
│   │   ├── kalloc.c     # 物理页引用计数、COW 统计
│   │   ├── proc.c       # procdump() 中调用 cowstats_print()
│   │   ├── riscv.h      # PTE_COW 及相关工具函数
│   │   ├── trap.c       # 缺页进入 vmfault()
│   │   └── vm.c         # uvmcopy/vmfault/copyout/copyin/copyinstr
│   ├── user/cowtest.c   # 官方 COW 测试
│   ├── grade-lab-cow    # 官方评分脚本
│   └── time.txt         # 实验用时，当前内容为 12
├── scripts/
│   ├── 01-安装环境.sh          # WSL Ubuntu 中安装工具链与 QEMU
│   ├── 02-解压并编译运行.sh    # 解压源码包并 make LAB=cow qemu
│   ├── 03-一键评分.sh          # 写入 time.txt 并 make LAB=cow grade
│   └── 04-环境自检.sh          # 检查工具链、源码目录与 time.txt
└── report.md           # 完整实验报告
```

## 运行与验证（WSL Ubuntu）

脚本面向 WSL Ubuntu，安装 `gcc-riscv64-linux-gnu`、`binutils-riscv64-linux-gnu`、
`qemu-system-misc`、`make` 等。按顺序执行：

```bash
bash scripts/01-安装环境.sh
bash scripts/02-解压并编译运行.sh   # 需要 code/xv6-labs-2025.tar.gz
bash scripts/03-一键评分.sh 12      # 可选参数为 time.txt 中的小时数
bash scripts/04-环境自检.sh
```

注意：

- `02-解压并编译运行.sh` 在 `xv6-cow/code/` 下找到 `xv6-labs-2025.tar.gz`，
  解压到 `~/xv6-labs-2025` 后直接执行 `make LAB=cow qemu`。脚本本身不会复制 `code/` 下的文件。
- 源码压缩包已恢复到本目录，其内容包含本实验修改后的内核代码、`cowtest.c`、`grade-lab-cow`
  与 `time.txt`；`code/` 目录保留为便于单独查看的修改文件副本。
- 未包含的文档/过程文件（不影响复现）：`01-优化改动说明.docx`、`优化改动.patch`、
  `交接文档.md`、`截图清单.md`。
