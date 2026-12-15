# xv6 文件系统实验

**摘要**：本实验以 xv6-riscv 为对象，分析了文件系统的磁盘布局、inode 与目录组织、路径查找及文件读写流程；完成了大文件支持与符号链接两项扩展，并在初版基础上做了目录写权限、`ls` 显示、自研边界测试与构建环境等改良。最终代码在干净镜像上通过 `symlinkedge`、`symlinktest`、`bigfile`、`usertests -q`（ALL TESTS PASSED）验证。

**关键词**：xv6；文件系统；inode；二级间接索引；符号链接；路径解析

---

## 一、实验目的与内容

1. 阅读 xv6 文件系统源码，理解磁盘布局、superblock、inode、目录项、位图与日志的组织方式。
2. 掌握路径查找（`namei`/`namex`/`dirlookup`）和文件读写（`readi`/`writei`/`bmap`）的基本流程。
3. 扩展 inode 数据块索引，实现二级间接索引与完整回收，使单文件支持 65803 个数据块，通过 `bigfile`。
4. 新增 `symlink()` 系统调用，扩展 `open()` 路径解析与 `O_NOFOLLOW`，通过 `symlinktest`。
5. 运行 `usertests -q` 验证扩展后的功能正确性与兼容性。
6. 在初版基础上修复目录写权限漏洞、完善 `ls` 软链显示，并补充自研边界测试。

## 二、实验环境

| 项目   | 内容                                                                        |
| ---- | ------------------------------------------------------------------------- |
| 源码   | xv6-riscv，`xv6-lab9-v1/`                                                  |
| 宿主机  | Windows 11，无管理员权限                                                         |
| 编译环境 | 便携 MSYS2（`tools/msys64`），GCC 14.2，QEMU 11.1.3                             |
| 构建方式 | `riscv32-unknown-elf-gcc -march=rv64gc -mabi=lp64`；`ld -m elf64lriscv`    |
| 构建结果 | `kernel/kernel` 为 `elf64-littleriscv`；`fs.img` 100 MB；`-Wall -Werror` 零警告 |

本机无法启用 WSL（组件启用需要管理员权限并重启），因此采用免安装 MSYS2。RISC-V GCC 后端与 binutils 同时支持 ELF32/ELF64；xv6 全程 `-nostdlib`，不需要 newlib 的 RV64 多库，故以 `-mabi=lp64` 生成 RV64 代码。`objdump -f` 确认产物为 `elf64-littleriscv`，全部测试通过。

构建与测试命令：

```powershell
$env:MSYSTEM='UCRT64'
tools\msys64\usr\bin\bash.exe -lc 'bash tools/build.sh'
python tools\run_xv6.py
```

`tools/build.sh` 执行 `make clean` 后完整构建；`tools/run_xv6.py` 启动 QEMU、注入测试命令，并把完整输出写入 `tools/qemu_full.log`；`tools/rebuild_fs.sh` 仅重建 `fs.img`。

---

## 三、文件系统源码分析

### 3.1 磁盘布局

xv6 磁盘分为六个区域。以本次 `FSSIZE=100000` 的镜像为例：

| 区域           | 块号       | 块数    | 说明                                                                            |
| ------------ | --------:| -----:| ----------------------------------------------------------------------------- |
| boot         | 0        | 1     | 引导块，文件系统不使用                                                                   |
| superblock   | 1        | 1     | `magic`、`size`、`nblocks`、`ninodes`、`nlog`、`logstart`、`inodestart`、`bmapstart` |
| log          | 2–32     | 31    | 1 个日志头 + `LOGBLOCKS=30` 个数据块                                                  |
| inode blocks | 33–45    | 13    | 磁盘 inode 数组                                                                   |
| free bitmap  | 46–58    | 13    | 每个数据块 1 bit                                                                   |
| data blocks  | 59–99999 | 99941 | 文件与目录内容                                                                       |

`superblock` 定义在 `kernel/fs.h:13`。`mkfs` 根据 `FSSIZE` 计算并打印：`nmeta 59`（boot+super 2、log 31、inode 13、bitmap 13），数据区 99941 块，总计 100000 块，即 100,000 × 1024 B ≈ 97.7 MiB。

位图每块覆盖 `BPB = BSIZE × 8 = 8192` 个数据块，`BBLOCK(b, sb)` 计算块 b 所在的位图块。`balloc`/`bfree`（`kernel/fs.c:68`、`kernel/fs.c:94`）通过位图分配与释放数据块。

### 3.2 inode 与目录的组织

磁盘 inode（`kernel/fs.h:33`）：

```c
struct dinode {
  short type;              // T_DIR / T_FILE / T_DEVICE / T_SYMLINK
  short major;
  short minor;
  short nlink;
  uint size;               // 文件字节数
  uint addrs[NDIRECT + 2]; // 数据块地址
};
```

实验后 `NDIRECT=11`，`addrs[13]`，结构体仍为 8 + 4 + 13×4 = 64 字节，`IPB = 1024/64 = 16`，不破坏磁盘对齐。内存中的 `struct inode`（`kernel/file.h:17`）额外维护 `dev`、`inum`、`ref`、`lock`、`valid`；`iget`（`kernel/fs.c:249`）按 `(dev, inum)` 查缓存，`ilock`（`kernel/fs.c:295`）从磁盘读入，`iupdate`（`kernel/fs.c:228`）回写。

目录本质上是内容为 `struct dirent` 数组的文件：

```c
struct dirent {
  ushort inum;
  char name[DIRSIZ];   // DIRSIZ = 14
};
```

根目录 inode 为 `ROOTINO=1`。`dirlookup`（`kernel/fs.c:634`）线性扫描查找名字；`dirlink`（`kernel/fs.c:662`）先查重，再复用空槽或追加新项。`.`、`..` 是普通目录项，`..` 使父目录 `nlink` 增加。

### 3.3 路径查找

`namei`（`kernel/fs.c:734`）的流程：

- 绝对路径从 `ROOTDEV/ROOTINO` 开始，相对路径从进程 `cwd` 开始；
- `skipelem`（`kernel/fs.c:705`）逐个切出路径分量，跳过重复的 `/`；
- 对当前 inode 加锁，要求 `ip->type == T_DIR` 且 `nlink != 0`，再 `dirlookup` 得到下一级；
- `nameiparent` 在最后一个分量前停下，供 `create`、`unlink`、`link` 使用。

`namex` 不跟随**中间路径分量**的软链；若中间分量是软链而不是目录，会因类型检查失败。本实验只要求解析最后一个分量，这一限制在第六节说明。

### 3.4 读写流程与日志

写路径：

```
sys_write (kernel/sysfile.c:84)
  → filewrite (kernel/file.c:136)
    → begin_op / ilock / writei / iunlock / end_op
      → bmap (kernel/fs.c:421)            // 逻辑块号 → 磁盘块号
      → bread / either_copyin / log_write / brelse
      → iupdate
```

`writei`（`kernel/fs.c:586`）的要点：

```c
if (off > ip->size || off + n < off)
  return -1;
if (off + n > MAXFILE * BSIZE)   // 文件大小上限
  return -1;

for (tot = 0; tot < n; tot += m, off += m, src += m) {
  uint addr = bmap(ip, off / BSIZE);   // 必要时分配新块
  if (addr == 0)
    break;
  bp = bread(ip->dev, addr);
  m = min(n - tot, BSIZE - off % BSIZE);
  either_copyin(bp->data + (off % BSIZE), user_src, src, m);
  log_write(bp);                        // 块内容修改纳入日志
  brelse(bp);
}
if (off > ip->size)
  ip->size = off;
iupdate(ip);                            // bmap 可能新增 addrs，必须回写
return tot;
```

`readi`（`kernel/fs.c:552`）按 `min(size - off, n)` 截断，逐块 `bmap` + `bread` + `either_copyout`。

**日志**：所有块与位图修改先 `log_write`，`end_op`（`kernel/log.c:155`）提交。`log_write`（`kernel/log.c:224`）对同一块做“日志吸收”：

```c
for (i = 0; i < log.lh.n; i++)
  if (log.lh.block[i] == b->blockno)   // log absorption
    break;
```

`begin_op`（`kernel/log.c:129`）按 `(outstanding + 1) * MAXOPBLOCKS` 预留日志空间。`filewrite` 把写入切分为不大于

```
((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE = ((10-4)/2) × 1024 = 3072 字节
```

的块，保证单事务不超过日志容量。本实验每次写 1 KB，因此每个系统调用触发一次 `begin_op/end_op`，共 65803 次事务，这是大文件测试耗时较长的主因。

---

## 四、实验步骤（初版 + 改良版）

### 4.1 [初版] 大文件：索引结构与宏定义

#### 原理

inode 的 `addrs[]` 有 13 个 32 位块号。原版为 12 个直接块 + 1 个一级间接块；为增加二级间接块，直接块减为 11 个，仍保持 13 个槽位和 64 字节 inode：

```
11 direct + 1 single-indirect(256) + 1 double-indirect(256×256)
= 11 + 256 + 65536 = 65803 块
```

#### 步骤内容

`kernel/fs.h`：

```c
#define NDIRECT   11
#define NINDIRECT (BSIZE / sizeof(uint))        // 256
#define NDINDIRECT (NINDIRECT * NINDIRECT)      // 65536
#define MAXFILE (NDIRECT + NINDIRECT + NDINDIRECT) // 65803

struct dinode {
  short type; short major; short minor; short nlink;
  uint size;
  uint addrs[NDIRECT + 2];   // 11 直接 + 1 一级 + 1 二级
};
```

`kernel/file.h` 同步改为 `uint addrs[NDIRECT + 2];`；`kernel/param.h:11` 调整：

```c
#define MAXOPBLOCKS 10
#define LOGBLOCKS   (MAXOPBLOCKS * 3)  // 30
#define NBUF        (MAXOPBLOCKS * 3)  // 30
#define FSSIZE      100000             // 约 100MB 镜像
```

#### 结果

- 编译通过，`dinode` 仍为 64 字节，`IPB=16`。
- `MAXFILE=65803`，最大文件 65803 × 1024 = 67,382,272 B ≈ 64.26 MiB。
- `fs.img` 100,000 × 1024 = 102,400,000 B ≈ 97.7 MiB。

#### 分析

若保留 12 个直接块再增加二级间接，`addrs[14]` 会使 dinode 变为 68 字节，`IPB` 不再是整数，破坏磁盘布局。改为 11 个直接块后地址槽仍为 13 个，布局兼容；仅 4 KiB 以内文件多一次间接寻址，相对 64 MiB 容量收益可忽略。

### 4.2 [初版] 大文件：`bmap()` 二级间接索引

#### 原理

`bmap(ip, bn)` 把逻辑块号映射为磁盘块号，块不存在时按需分配。二级间接需要两级下标：

1. 减去直接块、一级间接覆盖范围；
2. `idx1 = bn / NINDIRECT` 定位二级根表中的一级索引块；
3. `idx2 = bn % NINDIRECT` 定位该一级表中的数据块地址。

#### 步骤内容

`kernel/fs.c:421`：

```c
uint addr, *a, *a2;
struct buf *bp, *bp2;
uint idx1, idx2;

// Map logical block bn to a disk block, allocating blocks as needed.
if(bn < NDIRECT){                       // 直接块
  if((addr = ip->addrs[bn]) == 0)
    ip->addrs[bn] = addr = balloc(ip->dev);
  return addr;
}
bn -= NDIRECT;

if(bn < NINDIRECT){                     // 一级间接
  if((addr = ip->addrs[NDIRECT]) == 0)
    ip->addrs[NDIRECT] = addr = balloc(ip->dev);
  bp = bread(ip->dev, addr);
  a = (uint*)bp->data;
  if((addr = a[bn]) == 0){
    a[bn] = addr = balloc(ip->dev);
    log_write(bp);
  }
  brelse(bp);
  return addr;
}
bn -= NINDIRECT;

if(bn < NDINDIRECT){                    // 二级间接
  if((addr = ip->addrs[NDIRECT+1]) == 0)
    ip->addrs[NDIRECT+1] = addr = balloc(ip->dev);
  bp = bread(ip->dev, addr);
  a = (uint*)bp->data;

  // First level: select the table in the double-indirect root.
  idx1 = bn / NINDIRECT;
  if((addr = a[idx1]) == 0){
    a[idx1] = addr = balloc(ip->dev);
    log_write(bp);
  }
  brelse(bp);

  // Second level: select the data block inside that table.
  bp2 = bread(ip->dev, addr);
  a2 = (uint*)bp2->data;

  idx2 = bn % NINDIRECT;
  if((addr = a2[idx2]) == 0){
    a2[idx2] = addr = balloc(ip->dev);
    log_write(bp2);
  }
  brelse(bp2);
  return addr;
}
panic("bmap: out of range");
```

`writei` 入口上限（`kernel/fs.c:593`）：

```c
if (off + n > MAXFILE * BSIZE)
  return -1;
```

#### 结果

- 块 0–65802 均可寻址，`bigfile` 写入与读回一致。
- 满文件元数据：1 个一级间接 + 256 个二级表 + 1 个二级根 = 258 块；加 65803 个数据块，共 66061 块，小于数据区 99941 块。

#### 分析

- 新分配的间接块必须 `log_write`，否则崩溃恢复后 inode 会指向未持久化的块；
- 返回数据块号前必须 `brelse` 间接块，避免长期占用缓冲；
- 三个区间：直接 0–10、一级 11–266、二级 267–65802；65803 及以上由 `writei` 拦截，不应到达 `panic`；
- 满文件寻址需 3 次 `bread`（二级根、一级表、数据块），比直接块多两次缓存访问。

### 4.3 [初版] 大文件：`itrunc()` 级联回收

#### 原理

删除文件或 `O_TRUNC` 时，`itrunc` 释放全部数据块和两级索引块并清空位图。若漏释放会泄漏空间；若对空槽 `bread(0)`，会读错块甚至死锁。

#### 步骤内容

`kernel/fs.c:484`：

```c
// Free direct blocks, then the indirect tables and their entries.
for(i = 0; i < NDIRECT; i++){
  if(ip->addrs[i]){
    bfree(ip->dev, ip->addrs[i]);
    ip->addrs[i] = 0;
  }
}

if(ip->addrs[NDIRECT]){                 // 一级间接
  bp = bread(ip->dev, ip->addrs[NDIRECT]);
  a = (uint*)bp->data;
  for(j = 0; j < NINDIRECT; j++)
    if(a[j])
      bfree(ip->dev, a[j]);
  brelse(bp);
  bfree(ip->dev, ip->addrs[NDIRECT]);
  ip->addrs[NDIRECT] = 0;
}

// The double-indirect root points to NINDIRECT first-level tables.
if(ip->addrs[NDIRECT+1]){               // 二级间接
  bp = bread(ip->dev, ip->addrs[NDIRECT+1]);
  a = (uint*)bp->data;
  for(j = 0; j < NINDIRECT; j++){
    if(a[j]){
      bp2 = bread(ip->dev, a[j]);
      a2 = (uint*)bp2->data;
      for(k = 0; k < NINDIRECT; k++)
        if(a2[k])
          bfree(ip->dev, a2[k]);
      brelse(bp2);
      bfree(ip->dev, a[j]);
    }
  }
  brelse(bp);
  bfree(ip->dev, ip->addrs[NDIRECT+1]);
  ip->addrs[NDIRECT+1] = 0;
}

ip->size = 0;
iupdate(ip);
```

#### 结果

- `bigfile` 末尾 `unlink` 成功释放 65803 个数据块与 258 个索引块。
- 删除后继续运行 `usertests`（含再次创建大文件的 `writebig`）通过，空间可复用。

#### 分析

- `if(a[j])` / `if(a2[k])` 不可省：空槽为 0，`bread(0)` 会读错块；
- 先 `brelse` 再 `bfree`，避免对正在读取的缓冲块修改位图；
- 满文件释放 66061 块，但被修改的位图块仅约 9–10 个（每张位图覆盖 8192 块），加 inode 块；`log_write` 吸收后远小于 30，不会触发 `too big a transaction`；
- 最后 `ip->size=0` 并 `iupdate`，保证 inode 与位图一致。

### 4.4 [初版] 大文件：`bigfile` 测试

#### 原理

`bigfile` 取 `N=65803`（等于 `MAXFILE`），逐块写 1024 字节并用块号填充校验，逐块读回比对，最后删除，同时验证索引上界、一致性、回收。

#### 步骤内容

`user/bigfile.c`：

```c
int N = 65803; // MAXFILE
unlink("bigfile");
fd = open("bigfile", O_CREATE | O_RDWR);
for(i = 0; i < N; i++){
  memset(buf, i, BSIZE);
  if(write(fd, buf, BSIZE) != BSIZE) exit(1);
}
close(fd);

fd = open("bigfile", 0);
for(i = 0; i < N; i++){
  if(read(fd, buf, BSIZE) != BSIZE) exit(1);
  for(j = 0; j < BSIZE; j++)
    if(buf[j] != (i & 0xFF)) exit(1);
}
close(fd);
unlink("bigfile");
printf("bigfile done; ok\n");
```

#### 结果

最终代码实测：

```
bigfile test
bigfile done; ok
```

耗时 **587.8 秒**。初版截图 `截图/22.png` 同样显示 `bigfile done; ok`。

#### 分析

- 65803 次 1 KB 写，每次一个日志事务，QEMU 软件模拟下接近 10 分钟属正常；
- 写满 `MAXFILE` 块，覆盖二级间接最后一个逻辑块 65802，有效验证上界；
- 逐字节读回可发现索引错位、块复用或日志丢失；
- 删除后无空间泄漏，为 `usertests` 的大文件用例留出空间。

### 4.5 [初版] 符号链接：类型、系统调用与创建

#### 原理

符号链接不引入新的磁盘结构：新建 `T_SYMLINK` inode，把目标路径字符串作为文件内容写入数据块，`ip->size` 即字符串长度。系统调用需要编号、内核注册、用户态汇编桩与 C 声明。

#### 步骤内容

```c
// kernel/stat.h
#define T_SYMLINK 4
// kernel/fcntl.h
#define O_NOFOLLOW 0x800
// kernel/syscall.h
#define SYS_symlink 23
```

注册：`kernel/syscall.c` 增加 `extern uint64 sys_symlink(void);` 与 `[SYS_symlink] sys_symlink`；`user/usys.pl` 增加 `entry("symlink")`；`user/user.h` 增加 `int symlink(const char*, const char*);`。

创建（`kernel/sysfile.c:582`）：

```c
uint64
sys_symlink(void)
{
  char target[MAXPATH], path[MAXPATH];
  struct inode *ip;

  if(argstr(0, target, MAXPATH) < 0 || argstr(1, path, MAXPATH) < 0)
    return -1;

  // The target path is stored as the new inode's data.
  begin_op();
  if((ip = create(path, T_SYMLINK, 0, 0)) == 0){
    end_op();
    return -1;
  }

  // Store the target string in the symlink's data blocks.
  if(writei(ip, 0, (uint64)target, 0, strlen(target)) != strlen(target)){
    iunlockput(ip);
    end_op();
    return -1;
  }
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return 0;
}
```

`user/ln.c` 支持 `ln -s old new`。`create`（`kernel/sysfile.c:270`）对已存在路径只在“新建普通文件且旧 inode 是 `T_FILE`/`T_DEVICE`”时复用；创建 `T_SYMLINK` 不会复用已有 inode，因此不会误覆盖文件或目录。

#### 结果

- `ln -s /testsymlink/b /testsymlink/a` 成功。
- 目标不存在时允许创建（悬空链接）。
- `symlinktest` 创建步骤通过。

#### 分析

- 目标串存于数据块，创建时 `writei` 会分配块；空目标串会得到 `size=0`，打开时按空路径处理，属边界情况；
- 目标长度受 `MAXPATH=128` 限制，超长由 `argstr` 返回 -1；
- 磁盘满导致 `writei` 失败时，`create` 已建立的目录项不会回滚，会残留空软链（第六节已知限制）。

### 4.6 [初版] 符号链接：`open()` 解析与 `O_NOFOLLOW`

#### 原理

`namei` 只找到路径最后一个分量的 inode，不按类型特殊处理；`sys_open` 拿到软链 inode 后读出目标路径，再 `namei` 重新查找，直到得到非软链 inode。设置最大深度防止循环；`O_NOFOLLOW` 跳过解析，直接打开软链本身。

#### 步骤内容

`kernel/sysfile.c:376`：

```c
int depth = 0;
char linkpath[MAXPATH];

while(ip->type == T_SYMLINK && !(omode & O_NOFOLLOW)){
  if(depth++ >= 10){                 // 最多解析 10 层
    iunlockput(ip); end_op(); return -1;
  }

  memset(linkpath, 0, MAXPATH);
  int read_len = ip->size < MAXPATH - 1 ? ip->size : MAXPATH - 1;

  if(readi(ip, 0, (uint64)linkpath, 0, read_len) != read_len){
    iunlockput(ip); end_op(); return -1;
  }
  linkpath[read_len] = '\0';         // 强制结尾

  iunlockput(ip);
  if((ip = namei(linkpath)) == 0){   // 悬空链接
    end_op(); return -1;
  }
  ilock(ip);
}
```

随后才进行 `T_DEVICE` 校验、`filealloc`、`fdalloc`，并按 `omode` 设置 `f->readable/f->writable`；`O_TRUNC` 且目标是 `T_FILE` 时调用 `itrunc`。

#### 结果

- 悬空链接 `a -> b`（`b` 不存在）时 `open(a, O_RDWR)` 失败；
- 创建 `b` 写入 `hello` 后，`open(a, O_RDONLY)` 读到 `hell`；
- `open(a, O_RDWR | O_NOFOLLOW)` 成功，`fstat` 类型为 `T_SYMLINK`；
- `c -> a -> b` 链式解析成功。

#### 分析

- 深度 10 覆盖正常链式链接，并使 `l1 -> l2 -> l1` 在有限步内失败；
- `read_len` 截断 + 显式补 `\0` 防止目标串占满 `MAXPATH` 时越界或带入脏数据；
- `iunlockput` 后再 `namei`，避免持锁递归查路径造成死锁/泄漏；新 inode 再 `ilock`；
- `O_NOFOLLOW` 只影响最后一个分量；中间分量为软链时 `namex` 仍会失败（已知限制）。

### 4.7 [初版] 符号链接：拒写软链

#### 原理

软链内容就是目标路径。若允许 `write`，可能覆盖目标串；而 `symlinktest` 会用 `O_NOFOLLOW` 打开 `a` 并写 `"XXXX"`，之后还要通过 `c -> a -> b` 读取 `b`，因此必须拒绝写 `T_SYMLINK`。

#### 步骤内容

`kernel/sysfile.c:95`：

```c
// A symlink stores its target path as data; refuse writes to it.
if(f->type == FD_INODE){
  ilock(f->ip);
  if(f->ip->type == T_SYMLINK){
    iunlock(f->ip);
    return -1;
  }
  iunlock(f->ip);
}

return filewrite(f, p, n);
```

该检查位于 `filewrite` 之前、尚未 `begin_op`，直接返回 -1 不会漏掉 `end_op`。

#### 结果

- 测试中 `write(fd, "XXXX", 4)` 返回 -1，`b` 内容仍为 `hello`；
- `c -> a -> b` 打开与读取正常，`symlinktest` 输出 `test symlinks: ok`。

#### 分析

- 若把检查放进 `begin_op` 之后直接 `return -1`，会跳过 `end_op`，日志系统卡死；
- 从 Linux 语义看，`O_NOFOLLOW` 打开软链后写软链通常应失败（`ELOOP`/`EINVAL` 等），拒写与路径保护目标一致；
- 不带 `O_NOFOLLOW` 地写目标文件不受影响，因为 `open` 已解析到目标 inode。

### 4.8 [改良版] 修复 `O_NOFOLLOW` 触发的目录误判

#### 原理

`sys_open` 原本用 `omode != O_RDONLY` 判断目录是否被可写打开。引入 `O_NOFOLLOW` 后，`O_RDONLY | O_NOFOLLOW = 0x800 != 0`，被误判为可写，导致 `ls` 用 `O_NOFOLLOW` 打开目录失败。正确判据是写意图：`omode & (O_WRONLY | O_RDWR)`。

#### 步骤内容

原检查（`kernel/sysfile.c:366`）与软链解析后的复查（`kernel/sysfile.c:405`）均改为：

```c
if (ip->type == T_DIR && (omode & (O_WRONLY | O_RDWR))) {
  iunlockput(ip);
  end_op();
  return -1;
}
```

解析后复查的必要性：原检查只覆盖路径本身，软链目标可能是目录。

#### 结果

- `ls /` 正常列出目录（类型 1），不再出现 `ls: cannot stat //sedir`；
- `symlinkedge` 中“软链指向目录 + `O_WRONLY`/`O_RDWR`”仍正确失败；
- “软链指向目录 + `O_RDONLY`”与 `O_RDONLY|O_NOFOLLOW` 均可打开。

#### 分析

- 该 bug 由新标志位与原判据交互引起，只在“对目录使用 `O_NOFOLLOW`”时暴露，官方 `symlinktest` 不覆盖；自研测试与 `ls` 发现；
- 解析后不复查会出现“以可写方式打开目录”，可能写坏目录数据；
- 位掩码判断写意图比“是否等于 `O_RDONLY`”健壮，后续增加标志位也不会误判。

### 4.9 [改良版] `ls` 显示软链

#### 原理

xv6 的用户态 `stat()` 是 `open(path, O_RDONLY) + fstat()`，会跟随软链。要显示软链自身，需用 `O_RDONLY|O_NOFOLLOW` 打开目录项再 `fstat`（类似 `lstat`）。

#### 步骤内容

`user/ls.c`：

```c
switch (st.type) {
case T_DEVICE:
case T_FILE:
case T_SYMLINK:
  printf("%s %d %d %d\n", fmtname(path), st.type, st.ino, (int)st.size);
  break;
...
}

// 目录列表循环内
int fd2 = open(buf, O_RDONLY | O_NOFOLLOW);
if (fd2 < 0 || fstat(fd2, &st) < 0) { ... }
close(fd2);
printf("%s %d %d %d\n", fmtname(buf), st.type, st.ino, (int)st.size);
```

#### 结果

`ls /` 实测（节选）：

```
sedir          1 27 96
testsymlink    1 28 80
ldir           1 32 32
llink          4 33 5
```

`llink` 类型 4（`T_SYMLINK`），大小 5 是目标串 `/ldir` 的长度；目录类型 1。

#### 分析

- `O_NOFOLLOW` 使悬空软链也能列出（fstat 打开软链 inode 本身）；
- 普通文件与目录行为不变，只多一次 `open/close`；
- 若要统计软链目标，应另设选项或使用跟随语义的 `stat`。

### 4.10 [改良版] 自研 `symlinkedge` 边界测试

#### 原理

官方 `symlinktest` 覆盖创建、链式解析、`O_NOFOLLOW` 与拒写，但未覆盖软链指向目录、循环链、悬空链、unlink 语义等边界。自研测试验证改良版的目录写检查与软链语义。

#### 步骤内容

新增 `user/symlinkedge.c` 并加入 `Makefile` 的 `UPROGS`：

1. 在已存在路径上创建软链 → 失败；
2. 软链指向目录：`O_WRONLY`/`O_RDWR` 失败，`O_RDONLY` 成功；
3. `O_NOFOLLOW` 打开后 `fstat` 类型为 `T_SYMLINK`；
4. 循环链接 `l1 -> l2 -> l1` → 打开失败；
5. 悬空链接普通打开失败，`O_NOFOLLOW` 打开成功；
6. `unlink` 软链只删链接，目标文件仍在且内容不变；
7. 清理临时链接，输出 `symlinkedge: ok`。

#### 结果

```
symlinkedge: ok
```

耗时约 0.3 秒。

#### 分析

- 第 2 项直接验证步骤 4.8 的目录写检查；
- 第 4 项验证 10 层深度限制；
- 第 6 项确认软链与目标引用关系独立；
- 第 3/5 项验证 `O_NOFOLLOW` 的“打开软链本身”语义；
- 测试结束清理链接，避免污染后续 `usertests`。

---

## 五、构建、验证与最终检查

### 5.1 构建与自动化测试环境

#### 原理

本机为 Windows 且无管理员权限，WSL 组件启用需要提权并重启。采用免安装 MSYS2：RISC-V GCC 与 binutils 同时支持 ELF32/ELF64，配合 `-march=rv64gc -mabi=lp64` 生成 RV64 代码；xv6 全程 `-nostdlib`，不需要 newlib 的 RV64 多库。

#### 步骤内容

1. 下载 MSYS2 base（清华镜像），解压到 `tools/msys64`；
2. 配置 pacman 镜像为清华源，安装 `make`、`perl`、`gcc`、`riscv32-unknown-elf-gcc`、`qemu`；
3. 构建脚本 `tools/build.sh`：

```bash
make -j4 TOOLPREFIX=riscv32-unknown-elf- \
  CC="riscv32-unknown-elf-gcc -mabi=lp64" \
  LD="riscv32-unknown-elf-ld -m elf64lriscv" \
  kernel/kernel fs.img
```

4. 测试驱动 `tools/run_xv6.py`：启动 QEMU，注入测试命令，按成功标记判定，出现 `panic:`/`failed` 快速失败；提供 `smoke`、`quick`、`full` 三种模式；
5. 只重建镜像时使用 `tools/rebuild_fs.sh`。

#### 结果

- `riscv32-unknown-elf-gcc 14.2.0` 产出 `elf64-littleriscv`；
- `kernel/kernel` 构建成功，`fs.img` 100 MB，`-Wall -Werror` 零警告；
- 自动化驱动可完整跑完全部测试，日志写入 `tools/qemu_full.log`。

#### 分析

- 用 `riscv32-` 前缀但 `-mabi=lp64`，是让同一套 RISC-V 后端按 RV64 生成代码；已用 `objdump -f` 与全部测试验证；
- 不要直接 `make qemu`：其版本检查依赖 `bc`，Windows 下控制台交互也不便；直接启动 QEMU 更可控；
- 中断测试后 `fs.img` 会残留文件（如 `/testsymlink`），下次必须重建干净镜像，否则 `symlinktest` 的 mkdir 会失败。

### 5.2 最终全量回归

#### 原理

最终代码包含初版功能与改良版修复，必须在全新 `fs.img` 上验证：既确认大文件/软链功能，又确认原有文件系统行为未被破坏。

#### 步骤内容

1. `make clean` 或 `tools/rebuild_fs.sh` 生成干净镜像；
2. 启动 QEMU，依次执行 `symlinkedge`、`symlinktest`、`mkdir /ldir; ln -s /ldir /llink; ls /`、`bigfile`、`usertests -q`。

#### 结果

| 测试             | 结果                            | 耗时      |
| -------------- | ----------------------------- | ------- |
| `symlinkedge`  | ok                            | 0.3 s   |
| `symlinktest`  | ok                            | 0.3 s   |
| `ls /` 软链显示    | `llink 4 33 5`                | 0.3 s   |
| `bigfile`      | `bigfile done; ok`            | 587.8 s |
| `usertests -q` | **ALL TESTS PASSED**（69 项 OK） | 629.6 s |

#### 分析

- `usertests -q` 的 `writebig` 再次写入/读回 65803 个块，是耗时主因；
- 日志中的少量 `usertrap(): unexpected scause 0xf` 来自 `lazy_copy`/`partial_write` 等故意触发页错误的用例，随后均 OK；
- 软链与大文件同时通过，说明两项扩展互不干扰；
- 文件创建、删除、截断、目录、日志、并发进程等测试全部通过，兼容性保持。

### 5.3 代码注释与风格检查

#### 检查内容

- **语言与风格**：内核与用户态新增注释统一使用英文 `//`，解释“为什么”而非重复代码；`kernel/` 中未引入中文注释。
- **覆盖点**：拒写软链的原因、软链目标串的存储位置、`bmap` 两级下标含义、`itrunc` 级联顺序与空槽防护、解析后目录检查、`ls` 的 `O_NOFOLLOW` 目的。
- **格式**：`Makefile` 的 `UPROGS` 条目统一为 Tab 缩进（原先 `_bigfile`、`_symlinkedge` 混用空格）。

#### 修改

本次在 `kernel/sysfile.c` 补充 3 处注释、`kernel/fs.c` 补充 5 处注释，并统一 `Makefile` 缩进。注释为新增说明行，未改变代码逻辑。

#### 结果

- 重新构建通过，零警告；
- 快速回归 `symlinkedge`、`symlinktest`、`ls /` 全部通过（各约 0.3 s）；
- `bigfile`、`usertests -q` 此前已在逻辑完全相同的代码上通过；注释/缩进不改变语义。

#### 分析

新增注释集中在读者最容易误解的地方（二级下标、空槽 `bread(0)`、拒写软链、`O_NOFOLLOW` 目录判据），没有对显然的循环或赋值加冗余注释，符合 xv6 现有风格。

---

## 六、问题与解决清单

| #   | 问题现象                                                | 原因                                                 | 解决                                             | 验证                          |
| --- | --------------------------------------------------- | -------------------------------------------------- | ---------------------------------------------- | --------------------------- |
| 1   | 交接文档写 `LOGSIZE 100`，与实际不符                           | 文档沿用旧宏名，实际为 `LOGBLOCKS/NBUF`                       | 改为 `MAXOPBLOCKS*3 = 30`，说明 `nlog = 31`         | 截图 21 与 `kernel/param.h` 一致 |
| 2   | 文档称 `sys_write` 拦截放在 `begin_op/end_op` 之间           | 描述位置错误；放事务中间直接 return 会漏 `end_op`                  | 明确放在 `filewrite()` 之前、事务之外                     | 代码审阅；日志未死锁                  |
| 3   | `ls /` 报 `cannot stat //sedir`                      | `omode != O_RDONLY` 把 `O_RDONLY\|O_NOFOLLOW` 误判为可写 | 两处目录检查改为 `omode & (O_WRONLY\|O_RDWR)`          | `ls /` 正常                   |
| 4   | 软链指向目录时 `O_WRONLY` 可能被打开                            | 目录检查只在解析前执行                                        | 解析循环后再次检查                                      | symlinkedge 第 2 项通过         |
| 5   | `ls` 看不到软链类型                                        | `stat()` 跟随软链；无 `T_SYMLINK` 分支                     | 目录项用 `open(O_RDONLY\|O_NOFOLLOW)+fstat`，新增分支   | `llink 4 33 5`              |
| 6   | 已存在 `/testsymlink` 时 `symlinktest` 报 `mkdir failed` | 中断测试后 `fs.img` 脏                                   | 测试前 `make clean`/`rebuild_fs.sh`               | 干净镜像下通过                     |
| 7   | 误以为测试死锁                                             | `bigfile`/`writebig` 逐块写，每块一次日志事务                  | 自动驱动按标记判定；耐心等待并记录耗时                            | 587.8 s / 629.6 s 正常通过      |
| 8   | 无法使用 WSL                                            | 非管理员，WSL 需提权并重启                                    | 便携 MSYS2 + QEMU，RV32 工具链以 `-mabi=lp64` 生成 RV64 | `elf64-littleriscv`，全部测试通过  |
| 9   | `make qemu` 无法直接运行                                  | 版本检查依赖 `bc`，Windows 控制台交互不便                        | 直接启动 QEMU，由 Python 驱动                          | 自动化测试完整执行                   |
| 10  | 官方“并发测试”显示 ok                                       | `concurrentsymlink()` 只是空实现                        | 如实说明，不声称验证并发                                   | 代码审阅                        |
| 11  | 对软链 `write` 返回 -1                                   | 软链内容用作目标路径，写入会破坏解析；官方测试会写 `XXXX`                   | 保留 `sys_write` 拦截                              | `b` 未变；`c -> a -> b` 通过     |
| 12  | 中间路径分量为软链时打开失败                                      | `namex` 要求中间 inode 为 `T_DIR`                       | 实验范围外，记录为限制                                    | 文档说明                        |
| 13  | `open(软链, O_CREATE)` 失败、悬空链不创建目标                    | `create()` 不复用 `T_SYMLINK`                         | 与 Linux 不同，记录为限制                               | 文档说明                        |
| 14  | 磁盘满时可能残留空软链目录项                                      | `create` 已建目录项，`writei` 失败未回滚                      | 记录为错误路径限制                                      | 文档说明                        |
| 15  | 日志出现 `unexpected scause 0xf`                        | `lazy_copy`/`partial_write` 故意触发页错误                | 预期行为                                           | 最终 `ALL TESTS PASSED`       |

---

## 七、结论与后续改进

本实验完成了 xv6 文件系统分析与两项扩展：

- **大文件**：`11 直接 + 256 一级 + 65536 二级`，单文件上限从 268 块提升到 **65803 块（约 64 MiB）**；`bmap` 正确实现两级索引与按需分配，`itrunc` 级联释放数据块与索引块；`bigfile` 通过且空间可回收。
- **符号链接**：新增 `T_SYMLINK` 与 `symlink()`，目标串存于数据块；`open()` 支持最多 10 层解析与 `O_NOFOLLOW`；`sys_write` 拒写保证测试语义；`ls` 以 lstat 语义显示软链；`symlinktest` 与 `symlinkedge` 通过。
- **兼容性**：最终代码在干净镜像上通过 `usertests -q` 的 69 项测试，`ALL TESTS PASSED`。
- **改良**：修复了 `O_NOFOLLOW` 目录误判这一真实 bug，完善了软链显示与边界测试，规范了注释与 Makefile 缩进。

后续可改进：让 `namex` 跟随中间路径分量的软链；在磁盘满等错误路径清理残留软链目录项；按 Linux 约定返回更精确的 `errno`；将 `bmap`/`itrunc` 的重复间接块逻辑抽为辅助函数（当前代码已验证，非必要不建议改动）。

---

## 附录 A：改动文件清单

| 类别     | 文件                                                                                            |
| ------ | --------------------------------------------------------------------------------------------- |
| 系统调用注册 | `Makefile`、`kernel/syscall.h`、`kernel/syscall.c`、`user/usys.pl`、`user/user.h`、`user/ln.c`     |
| 宏与结构体  | `kernel/stat.h`、`kernel/fcntl.h`、`kernel/fs.h`、`kernel/file.h`、`kernel/param.h`               |
| 核心逻辑   | `kernel/sysfile.c`（`sys_symlink`、`sys_open`、`sys_write`、目录写检查）、`kernel/fs.c`（`bmap`、`itrunc`） |
| 用户态命令  | `user/ls.c`（软链显示）                                                                             |
| 测试     | `user/symlinktest.c`、`user/bigfile.c`、`user/symlinkedge.c`、`Makefile` 的 `UPROGS`              |
| 文档/环境  | `report.md`、`tools/build.sh`、`tools/rebuild_fs.sh`、`tools/run_xv6.py`                         |

## 附录 B：复现命令

```powershell
# 完整构建（MSYS2 UCRT64）
$env:MSYSTEM='UCRT64'
tools\msys64\usr\bin\bash.exe -lc 'bash tools/build.sh'

# 仅重建文件系统镜像
tools\msys64\usr\bin\bash.exe -lc 'bash tools/rebuild_fs.sh'

# 快速回归（symlinkedge / symlinktest / ls）
python tools\run_xv6.py quick

# 全量回归（含 bigfile / usertests -q，耗时约 20 分钟）
python tools\run_xv6.py
```

- 内核：`xv6-lab9-v1/kernel/kernel`（`elf64-littleriscv`）
- 镜像：`xv6-lab9-v1/fs.img`（100 MB）
- 日志：`tools/qemu_full.log`（全量）、`tools/qemu_quick.log`（快速）

## 附录 C：关键代码位置

| 内容                              | 位置                                                                                          |
| ------------------------------- | ------------------------------------------------------------------------------------------- |
| superblock / 索引宏 / dinode / IPB | `kernel/fs.h:13`、`kernel/fs.h:26`、`kernel/fs.h:33`、`kernel/fs.h:43`                         |
| 位图分配/释放                         | `kernel/fs.c:68`、`kernel/fs.c:94`                                                           |
| inode 缓存与锁                      | `kernel/fs.c:249`、`kernel/fs.c:295`                                                         |
| 二级索引                            | `kernel/fs.c:421`                                                                           |
| 级联回收                            | `kernel/fs.c:484`                                                                           |
| 读写                              | `kernel/fs.c:552`、`kernel/fs.c:586`                                                         |
| 目录查找/链接                         | `kernel/fs.c:634`、`kernel/fs.c:662`                                                         |
| 路径解析                            | `kernel/fs.c:705`、`kernel/fs.c:734`                                                         |
| 日志                              | `kernel/log.c:129`、`kernel/log.c:155`、`kernel/log.c:224`                                    |
| 软链创建                            | `kernel/sysfile.c:582`                                                                      |
| `open` 解析与目录检查                  | `kernel/sysfile.c:340`、`kernel/sysfile.c:366`、`kernel/sysfile.c:376`、`kernel/sysfile.c:405` |
| 拒写软链                            | `kernel/sysfile.c:84`、`kernel/sysfile.c:95`                                                 |
| `ls` 软链显示                       | `user/ls.c:46`、`user/ls.c:61`                                                               |
