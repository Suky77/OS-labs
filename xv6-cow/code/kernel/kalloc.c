// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
  int refcount[(PHYSTOP - KERNBASE) / PGSIZE];
} kmem;

// COW 运行时统计。只有 COW 事件路径多一条原子加，非 COW 路径零开销；
// 由 procdump() 在按下 Ctrl-P 时调用 cowstats_print() 打印。
struct cowinfo cowinfo;

// 返回物理页 pa 对应的引用计数下标
static int
refindex(uint64 pa)
{
  return (int)((pa - KERNBASE) / PGSIZE);
}

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE){
    // 初始化时先把每页记成"1 个引用"，再交给 kfree 释放。
    // 这样 kfree 里的引用计数下溢检查在启动阶段同样成立，
    // 不需要为初始化路径开特例。
    kmem.refcount[refindex((uint64)p)] = 1;
    kfree(p);
  }
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;
  int ref;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // 引用计数判断、递减在同一个临界区完成；ref > 0 的共享页只减计数后直接返回。
  // 只有 ref == 0 时才需要第二次加锁把页挂回 freelist；memset 放在锁外，
  // 避免 4KB 清零长时间占用全局分配器锁（与基线一致）。
  // 与基线的关键区别：ref == 0 不再被静默放过，而是 panic，暴露
  // double-free / 释放未分配页；同时把基线的两次计数读取合并成一次。
  acquire(&kmem.lock);
  ref = kmem.refcount[refindex((uint64)pa)];
  if(ref <= 0)
    panic("kfree: refcount underflow");   // double-free / 释放未分配页
  ref--;
  kmem.refcount[refindex((uint64)pa)] = ref;

  if(ref > 0){
    // 还有别的页表在共享，只减计数，页继续有效。
    __sync_fetch_and_add(&cowinfo.shared_frees, 1);
    release(&kmem.lock);
    return;
  }
  release(&kmem.lock);

  // ref == 0：已无合法映射，且页还没挂回 freelist（kalloc 看不到它）。
  // 这段时间若有人 kref_inc，说明是 use-after-free，会触发上面的 panic。
  // memset 必须在挂回 freelist 之前完成，否则会覆盖 run->next。
  memset(pa, 1, PGSIZE);
  acquire(&kmem.lock);
  r = (struct run*)pa;
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r){
    kmem.freelist = r->next;
    kmem.refcount[refindex((uint64)r)] = 1;
  }
  release(&kmem.lock);

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}

// 增加引用计数：一页被新的 PTE 共享时调用
void
kref_inc(void *pa)
{
  int *ref;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kref_inc");

  acquire(&kmem.lock);
  ref = &kmem.refcount[refindex((uint64)pa)];
  // ref == 0 说明这一页已经被回收，还有人想共享它：典型的 use-after-free
  if(*ref <= 0)
    panic("kref_inc: page not allocated");
  if(*ref == 0x7fffffff)
    panic("kref_inc: refcount overflow");
  (*ref)++;
  release(&kmem.lock);
}

// 减少引用计数：语义上等价于 kfree（归零才回收）
void
kref_dec(void *pa)
{
  kfree(pa);
}

// 打印 COW 运行时统计。由 procdump() 在 Ctrl-P 时调用，
// 不改变 cowtest / usertests 的正常输出。
void
cowstats_print(void)
{
  uint64 shared_now = 0;

  acquire(&kmem.lock);
  for(int i = 0; i < (int)NELEM(kmem.refcount); i++){
    if(kmem.refcount[i] > 1)
      shared_now++;
  }
  release(&kmem.lock);

  printf("\n=== COW statistics ===\n");
  printf("  shared pages at fork        : %d\n", (int)cowinfo.pages_shared);
  printf("  writable pages marked COW   : %d\n", (int)cowinfo.pages_cow_marked);
  printf("  COW write faults            : %d\n", (int)cowinfo.cow_write_faults);
  printf("  pages copied on fault       : %d\n", (int)cowinfo.pages_copied);
  printf("  copyout privatizations      : %d\n", (int)cowinfo.copyout_priv);
  printf("  pages currently shared      : %d\n", (int)shared_now);
  printf("  shared frees (ref still > 0): %d\n", (int)cowinfo.shared_frees);
  printf("  lazy allocations            : %d\n", (int)cowinfo.lazy_allocs);
  printf("  allocation failures         : %d\n", (int)cowinfo.alloc_fail);
  printf("======================\n");
}
