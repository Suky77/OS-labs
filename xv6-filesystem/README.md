# xv6-filesystem — xv6 文件系统实验：大文件与符号链接

> 源码树为 `xv6-lab9-v1/`；说明文档为 `report.md`。

## 实验内容

- **文件系统分析**：说明 xv6 磁盘布局（boot、superblock、log、inode、bitmap、数据块）、
  inode/目录组织、`namei`/`namex`/`dirlookup` 路径查找、`readi`/`writei`/`bmap` 读写流程与日志。
- **大文件支持**
  - `kernel/fs.h`：`NDIRECT=11`，`NINDIRECT=256`，`NDINDIRECT=256×256=65536`，
    `MAXFILE=65803` 块；`struct dinode` 的 `addrs[]` 为 `NDIRECT + 2 = 13` 项（11 直接 + 1 一级间接 + 1 二级间接），
    inode 仍为 64 字节。
  - `kernel/fs.c`：`bmap()` 实现二级间接索引并按需分配远程块；`itrunc()` 级联释放数据块与各级索引块。
  - `kernel/param.h`：`MAXOPBLOCKS=10`、`LOGBLOCKS=30`、`NBUF=30`、`FSSIZE=100000`。
  - 测试：`user/bigfile.c`（官方快速大文件测试），单文件上限从 268 块提升到 65803 块（约 64 MiB）。
- **符号链接**
  - `kernel/stat.h` 新增 `T_SYMLINK`；`kernel/fcntl.h` 新增 `O_NOFOLLOW`。
  - 新增 `symlink()` 系统调用（`kernel/syscall.h`、`syscall.c`、`sysfile.c`、`user/usys.pl`、
    `user/user.h`、`user/ln.c` 的 `-s` 选项）；目标路径字符串存放于数据块。
  - `sys_open()` 支持最多 10 层软链解析与 `O_NOFOLLOW`；`sys_write()` 拒绝写 `T_SYMLINK`。
  - 修复 `sys_open()` 对目录的写意图判断（`omode & (O_WRONLY | O_RDWR)`），并在软链解析后重新检查。
  - `user/ls.c` 使用 `O_RDONLY | O_NOFOLLOW` 打开目录项，按 `lstat` 语义显示软链类型与大小。
  - 测试：官方 `user/symlinktest.c`，以及自研 `user/symlinkedge.c`（覆盖指向目录的软链、
    循环链、悬空链、`O_NOFOLLOW`、`unlink` 语义等 7 项边界），均已加入 `Makefile` 的 `UPROGS`。

原报告记录的验证结果（当前目录未重新编译复测）：

| 测试 | 结果 | 报告耗时 |
|---|---|---|
| `symlinkedge` | `symlinkedge: ok` | 0.3 s |
| `symlinktest` | ok | 0.3 s |
| `ls /` 软链显示 | `llink 4 33 5` | 0.3 s |
| `bigfile` | `bigfile done; ok` | 587.8 s |
| `usertests -q` | `ALL TESTS PASSED`（69 项） | 629.6 s |

## 目录结构

```text
xv6-filesystem/
├── report.md          # 实验终版说明（含源码分析、实现步骤、验证结果、问题清单、附录）
├── tools/
│   ├── build.sh       # make clean 后完整构建 kernel/kernel 与 fs.img
│   ├── rebuild_fs.sh  # 仅重建 fs.img
│   └── run_xv6.py     # 启动 QEMU 并自动执行 smoke / quick / full 测试
└── xv6-lab9-v1/       # 完整 xv6-riscv 源码树（含本实验修改）
    ├── kernel/        # 内核源码；本实验主要修改 fs.h、fs.c、sysfile.c、syscall.c/.h、param.h、stat.h、fcntl.h、file.h
    ├── user/          # 用户程序；含 symlinktest.c、bigfile.c、symlinkedge.c 与修改后的 ls.c/ln.c
    ├── mkfs/          # 镜像制作工具（含 Windows 二进制 mkfs.exe）
    ├── Makefile       # 已加入 _symlinktest、_bigfile、_symlinkedge
    ├── test-xv6.py
    └── README         # MIT xv6 原始 README
```

改动文件清单详见 `report.md` 附录 A，关键代码位置见附录 C。

## 构建与测试

原实验环境为 Windows 11 + 便携 MSYS2（`tools/msys64`，GCC 14.2、QEMU 11.1.3），
使用 `riscv32-unknown-elf-gcc -mabi=lp64` 生成 RV64 代码。报告给出的完整构建命令：

```bash
make -j4 TOOLPREFIX=riscv32-unknown-elf- \
  CC="riscv32-unknown-elf-gcc -mabi=lp64" \
  LD="riscv32-unknown-elf-ld -m elf64lriscv" \
  kernel/kernel fs.img
```

启动 QEMU 后依次运行（建议在干净 `fs.img` 上测试）：

```text
symlinkedge
symlinktest
mkdir /ldir; ln -s /ldir /llink; ls /
bigfile
usertests -q
```

报告中的自动化流程由 `tools/` 下的脚本实现（原脚本缺失，以下脚本依据 `report.md`
记录的命令与模式重建）：

```bash
bash tools/build.sh       # make clean 后完整构建
bash tools/rebuild_fs.sh  # 仅重建 fs.img
python tools/run_xv6.py smoke   # 启动并检查基本 shell
python tools/run_xv6.py quick   # symlinkedge / symlinktest / ls
python tools/run_xv6.py         # 默认 full：含 bigfile 与 usertests -q，约 20 分钟
```

- `run_xv6.py` 启动 QEMU 并注入命令，按各测试的成功标记判定，遇到 `panic:` / `failed` 提前失败；
  日志写入 `tools/qemu_smoke.log`、`tools/qemu_quick.log` 或 `tools/qemu_full.log`。
- 上述脚本尚未在当前环境完整运行验证（本机没有 RISC-V 工具链与 QEMU）。

## 未包含的内容（非代码复现必需）

- 便携工具链 `tools/msys64/`（体积大，且已在 `.gitignore` 中忽略）。
- `交接文档.md`、截图目录与 `截图说明.txt`（报告中有引用，但不影响代码构建与测试）。
- 原实验目录中的 `.claude/settings.local.json` 已在工作区删除，该文件不属于实验内容。
