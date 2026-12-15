# xv6 Copy-on-Write（COW）实验报告

> 实验平台：xv6-labs-2025，官方 `origin/cow` 分支（`LAB=cow`）
> 实现与验证环境：WSL Ubuntu，`riscv64-linux-gnu-gcc`，`qemu-system-riscv64`
> 源码包：`code/xv6-labs-2025.tar.gz`（已包含本实验的完整修改与测试脚本）

---

## 一、实验目的

1. 理解 xv6 的虚拟内存机制：三级页表、PTE 权限位、缺页异常与 TLB 刷新。
2. 掌握 `fork()` 的写时复制（Copy-on-Write）实现：父子进程共享物理页，只在写入时复制。
3. 掌握物理页引用计数的维护方法，理解页的共享、私有化、回收与错误检测。
4. 处理 COW 与内核内存访问路径（`copyin` / `copyout` / `copyinstr`）及 lazy allocation 的兼容问题。
5. 使用 `cowtest`、`usertests -q` 与官方 `make LAB=cow grade` 验证实现正确性。

---

## 二、实验内容与要求

本实验在 xv6-labs-2025 的 COW 分支上完成以下内容：

1. **COW fork**：`uvmcopy()` 在 `fork()` 时不复制物理页，而是让子进程共享父进程的物理页，
   并维护物理页引用计数。
2. **页表标记**：对用户可写页清除 `PTE_W`、设置自定义软件位 `PTE_COW`；只读页和 guard page
   按原权限共享，不标 COW。
3. **缺页处理**：发生写缺页时，在 `vmfault()` 中分配新物理页、拷贝原页内容、恢复写权限、
   清除 `PTE_COW` 并递减旧页引用计数。
4. **引用计数回收**：`kfree()` / `kref_dec()` 仅当引用计数归零时把物理页放回空闲链表；
   `fork` 共享页时递增引用计数。
5. **内核拷贝路径**：`copyout()` 写入 COW 页前先完成私有化；`copyin()` / `copyinstr()`
   在访问 lazy 页时触发按需分配。
6. **可观测性**：增加 COW 运行时统计，通过 Ctrl-P（`procdump()`）查看。
7. **验收测试**：通过 `cowtest`（`simple`、`three`、`file`、`forkfork`）、
   `usertests -q` 以及官方 `make LAB=cow grade`。

---

## 三、实验原理

### 3.1 COW fork 的基本流程

1. 父进程调用 `fork()`，`uvmcopy(old, new, sz)` 遍历父进程用户地址空间。
2. 对每个已映射的页：
   - 取得父进程 PTE 对应的物理地址 `pa` 和标志 `flags`；
   - 若是用户可写页（`PTE_U | PTE_W`），将其标志改为只读并设置 `PTE_COW`，
     同时修改父进程的 PTE；
   - 在子进程页表中用 `mappages()` 映射同一个物理页 `pa`；
   - 调用 `kref_inc(pa)` 增加物理页引用计数。
3. 父子进程此后都只读共享同一物理页。任意一方写入触发 store page fault。
4. `usertrap()` 捕获缺页，调用 `vmfault(pagetable, stval, read=0)`：
   - 校验 PTE 为 `V=1, U=1, COW=1`；
   - 分配新页 `kalloc()`，把旧页内容 `memmove` 到新页；
   - 新 PTE 恢复 `PTE_W`、清除 `PTE_COW`，更新页表中的 PTE；
   - 按虚拟地址刷新 TLB（`sfence_vma_va(va)`）；
   - 对旧页执行 `kref_dec(oldpa)`。
5. 只有引用计数减到 0 时，旧物理页才 `memset` 并挂回空闲链表。

### 3.2 引用计数不变量

实现遵守以下不变量：

1. 在空闲链表上的页：`ref == 0`。
2. 已分配（`kalloc()` 返回）的页：`ref >= 1`。
3. 一个物理页被 N 个用户页表映射时：`ref == N`（页表页、内核栈、pipe 缓冲等不共享）。
4. 每次 `kfree()` 前必须有 `ref >= 1`；`kfree()` 后 `ref--`，只有归零才真正回收。
5. `kref_inc()` 只允许对 `ref >= 1` 的页调用。

关键状态转移：

| 事件 | 操作 | 引用计数变化 |
|---|---|---|
| 开机初始化 `freerange()` | 每页先置 1，再调用 `kfree()` | `1 → 0`，进入空闲链表 |
| `kalloc()` | 从空闲链表取一页 | `0 → 1` |
| `fork()` 共享一页 | 子进程映射父进程物理页 | `n → n+1` |
| COW 写缺页 | 新页 `kalloc()`，旧页解除一个映射 | 新页 `1`；旧页 `n → n-1` |
| `uvmunmap()` / 进程退出 | 解除映射并 `kfree()` | `n → n-1`，归零回收 |

注意事项：

- **只读页**（`U=1, W=0`）`fork` 后同样被共享，仍然必须 `kref_inc()`，只是不需要标 COW。
- **guard page**（`U=0, W=1`）用户不可访问，不应标记为 COW，但父子页表都指向该物理页，
  因此仍需要 `kref_inc()`。
- 已经带有 `PTE_COW` 的页再次 `fork` 时，不满足 `U+W` 条件，不会重复标 COW，
  但仍正常共享并递增引用计数。

### 3.3 lazy allocation 兼容

本分支中 `sbrk()` 只增加进程的 `sz`，并不立即建立全部页映射。因此：

- `uvmcopy()` 遍历地址空间时，`walk()` 返回空或 PTE 无效的页直接跳过，不复制也不计数。
- `vmfault()` 对未映射页走 lazy 分支：检查地址在栈 guard page 之上后，
  分配零页并用 `mappages()` 建立 `PTE_W | PTE_U | PTE_R` 映射；失败时 `kfree()` 回滚。
- `copyin()` / `copyinstr()` 读取未映射用户页时调用 `vmfault()` 触发按需分配；
  `copyout()` 负责内核向用户页写数据时的权限检查与 COW 私有化。

### 3.4 页表权限与 `copyout`

内核通过 `copyout()` 直接写用户物理内存，不经过用户态 MMU，因此不会自动触发缺页：

- 目标 PTE 必须存在、`PTE_U` 必须为 1，否则返回 `-1`；
- 若带 `PTE_COW`，先调用 `vmfault()` 完成私有化，再重新 `walk()` 取得新 PTE；
- 目标页若不可写（`PTE_W=0`，例如只读代码段），返回 `-1`，避免把数据写进代码段；
- 通过后直接 `memmove` 到物理地址，无需再经过 `walkaddr()`。

---

## 四、实现步骤与关键代码

### 4.1 `kernel/riscv.h`：COW 标志与 TLB 刷新

- 定义软件保留位：`#define PTE_COW (1L << 8)`，用于区分 COW 页与普通只读页。
- `sfence_vma()` 刷新整张 TLB，并补充 `"memory"` clobber 防止编译器重排。
- 新增 `sfence_vma_va(uint64 va)`：执行 `sfence.vma %0, zero`，只失效指定虚拟地址，
  用于 COW 私有化与 lazy 分配后的 TLB 同步。

### 4.2 `kernel/kalloc.c`：物理页引用计数

- `kmem` 中增加 `int refcount[(PHYSTOP - KERNBASE) / PGSIZE]`，通过 `refindex(pa)` 索引。
- `kalloc()`：从空闲链表取页后将对应引用计数置为 1。
- `freerange()`：初始化时先把每页引用计数置为 1，再调用 `kfree()` 释放，
  使初始化路径与正常释放路径遵循同一套下溢检查。
- `kfree()`：
  - 在锁内读取并检查 `ref`，若 `ref <= 0` 则 `panic("kfree: refcount underflow")`；
  - 递减后若 `ref > 0`（仍被其他页表共享），只更新计数并返回；
  - 若 `ref == 0`，锁外 `memset` 填充，再重新加锁把页插入空闲链表。
- `kref_inc()`：锁内检查 `ref <= 0`（use-after-free）与溢出，然后递增。
- `kref_dec()`：等价于 `kfree()`。
- `cowinfo` / `cowstats_print()`：记录并打印 COW 事件统计，由 Ctrl-P 触发。

### 4.3 `kernel/vm.c`：核心 COW 逻辑

1. **`uvmcopy()`**
   - 跳过 lazy 未建立映射的页；
   - 仅对 `PTE_U | PTE_W` 页清 `PTE_W`、置 `PTE_COW` 并同步修改父进程 PTE；
   - 子进程映射同一物理页后调用 `kref_inc()`；
   - 成功后调用 `sfence_vma()`；失败路径通过 `uvmunmap()` 回滚已建立映射并递减计数。

2. **`vmfault()`**
   - 地址超过进程 `sz` 时返回 0；
   - COW 页（`V=1, U=1, COW=1`）：
     - 读访问直接返回原物理页地址；
     - 写访问分配新页、复制内容、恢复 `PTE_W`、清除 `PTE_COW`，
       更新 PTE 后按 VA 刷新 TLB，并对旧页执行 `kref_dec()`；
   - 对已映射但非合法 COW 的页返回 0（由 `usertrap()` 终止进程）；
   - lazy 分支为未映射页分配清零页并建立映射，使用传入的 `pagetable` 参数，
     失败时释放新页并记录统计。

3. **`copyout()`**
   - 普通页只调用一次 `walk()` 获取 PTE；检查 `PTE_V` 与 `PTE_U`；
   - 遇到 `PTE_COW` 时调用 `vmfault()` 私有化并重新 `walk()` 取新 PTE；
   - 检查 `PTE_W` 后直接 `PTE2PA()` 写入物理内存。

4. **`copyin()` / `copyinstr()`**
   - `walkaddr()` 未命中时调用 `vmfault()` 触发 lazy 分配，两条路径行为保持一致。

### 4.4 `kernel/trap.c`：缺页入口

- `usertrap()` 进入时缓存一次 `scause`，避免后续中断改变寄存器值。
- `scause == 13`（load page fault）与 `scause == 15`（store/AMO page fault）
  交给 `vmfault(p->pagetable, r_stval(), (scause == 13) ? 1 : 0)` 处理。
- 非 COW 的非法访问在 `vmfault()` 返回 0 后由 `usertrap()` 杀死进程。

### 4.5 `kernel/defs.h` 与 `kernel/proc.c`

- `defs.h` 声明 `kref_inc` / `kref_dec`、`struct cowinfo`、`cowstats_print()` 以及
  `vmfault()` 等接口。
- `proc.c` 的 `procdump()` 末尾调用 `cowstats_print()`；在 xv6 运行时按 Ctrl-P
  可打印当前 COW 统计，不影响 `cowtest` 与 `usertests` 的正常输出。

### 4.6 测试与评分文件

- `user/cowtest.c`：COW 测试程序。
- `grade-lab-cow`：官方评分脚本。
- `time.txt`：实验用时（小时数，当前为 `12`），官方评分 `time` 项会检查它。

### 4.7 当前实现相对基础版本的完善

本目录中的代码在基础 COW 实现之上还包含以下完善（均不改变对外验收行为）：

- 引用计数全生命周期检查：初始化统一、`kfree()` 下溢检测、`kref_inc()` use-after-free 与溢出检测；
- guard page 不误标 COW，`vmfault()` 保留 `PTE_U` 检查；
- `uvmcopy()` 成功后显式刷新 TLB；COW 缺页与 lazy 分配按虚拟地址刷新 TLB；
- `copyout()` 普通页页表遍历由 2 次降为 1 次；`vmfault()` 复用已取得的 PTE；
- `copyinstr()` 增加 lazy 分配兜底；
- `usertrap()` 只读取一次 `scause`；
- 新增 `cowinfo` 运行时统计与 Ctrl-P 打印。

---

## 五、测试与验证

### 5.1 测试项目

`cowtest` 包含四个子测试（`main()` 中部分测试重复执行以检查页回收与独立性）：

| 子测试 | 验证内容 |
|---|---|
| `simple` | 分配超过一半物理内存后 `fork()`，子进程退出，父进程释放内存；`cowtest` 连续执行两次，验证第一次释放的物理页可被再次分配 |
| `three` | 父子孙三个进程分别写入共享内存，验证内容互不干扰且复制页最终可回收；执行三次 |
| `file` | 通过 `pipe` 与 `read()` 触发内核 `copyout()` 写入 COW 页，验证 `copyout()` 的 COW 私有化 |
| `forkfork` | 100 轮并发多次 `fork()`，验证页引用计数竞争下父进程内存不被破坏 |

`grade-lab-cow` 的评分项与分值：

| 评分项 | 分值 |
|---|---:|
| `simple` | 30 |
| `three` | 30 |
| `file` | 20 |
| `forkfork` | 20 |
| `usertests: copyin` | 5 |
| `usertests: copyout` | 5 |
| `usertests: all tests` | 19 |
| `time` | 1 |
| **合计** | **130** |

### 5.2 复现步骤

源码包位于 `code/xv6-labs-2025.tar.gz`。脚本位于 `scripts/`（面向 WSL Ubuntu）：

```bash
bash scripts/01-安装环境.sh          # 安装交叉工具链与 QEMU
bash scripts/02-解压并编译运行.sh    # 解压 code/xv6-labs-2025.tar.gz 到 ~/xv6-labs-2025 并启动
bash scripts/03-一键评分.sh 12       # 写入 time.txt 并执行 make LAB=cow grade
bash scripts/04-环境自检.sh          # 检查环境、源码目录与 time.txt
```

也可手动执行：

```bash
cd ~/xv6-labs-2025
echo 12 > time.txt
make clean
make LAB=cow kernel/kernel fs.img
make LAB=cow grade
```

交互式测试：

```bash
make LAB=cow qemu
# xv6 shell 中执行：
# cowtest
# usertests -q
```

### 5.3 已有实验记录的验证结果

根据已有实验记录（本次整理目录时未重新编译复测）：

- `make LAB=cow kernel/kernel fs.img` 编译通过，无错误；
- `make LAB=cow grade` 得分 **130/130**：
  - `simple: OK`（出现 2 次）、`three: OK`（出现 3 次）、`file: OK`、`forkfork: OK`；
  - `usertests: copyin: OK`、`usertests: copyout: OK`、`usertests: all tests: OK`；
  - `time: OK`。
- `cowtest` 输出 `ALL COW TESTS PASSED`；`usertests -q` 输出 `ALL TESTS PASSED`。
- Ctrl-P 可打印 `=== COW statistics ===`，记录中的一次示例输出：

```text
=== COW statistics ===
  shared pages at fork        : 410961
  writable pages marked COW   : 68647
  COW write faults            : 56648
  pages copied on fault       : 56648
  copyout privatizations      : 108
  pages currently shared      : 0
  shared frees (ref still > 0): 410961
  lazy allocations            : 0
  allocation failures         : 0
======================
```

统计中 `shared pages at fork`、`COW write faults`、`pages copied on fault` 与
`copyout privatizations` 非零，说明 fork 共享、COW 写缺页私有化和 `copyout`
私有化路径均实际执行。

---

## 六、问题处理与注意事项

1. **guard page 被误标 COW**：栈 guard page 为 `U=0, W=1`，若只判断 `PTE_W` 会将其标为 COW，
   导致父进程 PTE 被无谓改写并可能引发无限缺页。当前实现只对 `PTE_U + PTE_W` 的页标 COW，
   `vmfault()` 同时保留 `PTE_U` 检查。
2. **只读页仍需引用计数**：`U=1, W=0` 的页也被共享，必须 `kref_inc()`，否则提前回收会造成
   子进程访问已释放物理页。
3. **`copyout()` 写只读页**：内核直接写物理内存不会触发 MMU 缺页，必须在软件中检查
   `PTE_U`、`PTE_W`；COW 页私有化后需要重新 `walk()` 获取新 PTE。
4. **TLB 一致性**：修改页表后需要刷新 TLB；`uvmcopy()` 使用整表刷新，
   COW 缺页与 lazy 分配使用按虚拟地址刷新。
5. **评分用时文件**：`time.txt` 必须位于源码树根目录且内容为整数小时数，
   否则 `time` 项失败。
6. **退出 QEMU**：在 `-nographic` 模式下先按 `Ctrl-A`，松开后再按 `X`。

---

## 七、实验结论

1. 通过在 `uvmcopy()` 中共享物理页并维护引用计数，实现了 `fork()` 的写时复制，
   避免了复制整个地址空间的开销。
2. 在 `vmfault()` 中完成了 COW 写缺页的私有化流程，并兼容 lazy allocation、
   栈 guard page 和内核拷贝路径。
3. 物理页引用计数在所有映射与回收路径上保持一致，并加入了下溢、use-after-free
   与溢出检测，能够在错误发生时尽早定位。
4. 官方 `cowtest`、`usertests -q` 与 `make LAB=cow grade` 验证通过，记录得分为 130/130。

---

## 附录 A：目录结构

```text
xv6-cow/
├── README.md
├── report.md                     # 本文件：完整实验报告
├── code/
│   ├── xv6-labs-2025.tar.gz      # 完整可编译 xv6 源码包（含实验修改）
│   ├── grade-lab-cow             # 官方评分脚本
│   ├── time.txt                  # 实验用时（12）
│   ├── kernel/
│   │   ├── defs.h
│   │   ├── kalloc.c
│   │   ├── proc.c
│   │   ├── riscv.h
│   │   ├── trap.c
│   │   └── vm.c
│   └── user/
│       └── cowtest.c
└── scripts/
    ├── 01-安装环境.sh
    ├── 02-解压并编译运行.sh
    ├── 03-一键评分.sh
    └── 04-环境自检.sh
```

## 附录 B：关键代码位置

| 位置 | 内容 |
|---|---|
| `kernel/riscv.h` | `PTE_COW`、`sfence_vma()`、`sfence_vma_va()` |
| `kernel/kalloc.c` `freerange()` | 初始化每页引用计数为 1 后调用 `kfree()` |
| `kernel/kalloc.c` `kfree()` | 引用计数递减、下溢检查、归零回收 |
| `kernel/kalloc.c` `kalloc()` | 分配页并将引用计数置 1 |
| `kernel/kalloc.c` `kref_inc()` / `kref_dec()` | 引用计数增减与异常检测 |
| `kernel/kalloc.c` `cowstats_print()` | COW 运行时统计输出 |
| `kernel/vm.c` `uvmcopy()` | 共享物理页、标 COW、引用计数递增、回滚 |
| `kernel/vm.c` `vmfault()` | COW 私有化、lazy 按需分配 |
| `kernel/vm.c` `copyout()` | 用户页权限检查、COW 私有化、单次 `walk` |
| `kernel/vm.c` `copyin()` / `copyinstr()` | 缺页触发 lazy 分配 |
| `kernel/trap.c` `usertrap()` | 缓存 `scause`，把 13/15 缺页交给 `vmfault()` |
| `kernel/defs.h` | `cowinfo` 结构与相关函数声明 |
| `kernel/proc.c` `procdump()` | Ctrl-P 时调用 `cowstats_print()` |
