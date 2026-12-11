// 物理内存分配器：每个 CPU 一个 4KB 空闲链表，空闲页不足时从其他 CPU 窃取；
// 顶部预留一块 2MB 超级页池，供内核和用户页表的大块映射使用。
// 4KB 页带引用计数，用于写时复制；超级页被拆分后，其物理页转为普通页管理。

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void superfree(void *pa);

extern char end[];

// 超级页池位于普通内存之外，不与进程可用内存争抢。
#define SUPER_START MEMSTOP

// 物理页的管理方式：0 普通 4KB 页；1 仍属于完整的超级页；2 由超级页拆分而来。
#define PG_NORMAL 0
#define PG_SUPER  1
#define PG_SPLIT  2
#define PG_COW    3 // 来自写时复制保留池，释放时必须回到该池

struct run {
  struct run *next;
};

struct superrun {
  struct superrun *next;
};

struct kmem {
  struct spinlock lock;
  struct run *freelist;
};

static struct kmem kmems[NCPU];

static struct {
  struct spinlock lock;
  struct superrun *freelist;
  uint64 nfree;
} supermem;

static uint16 refcnt[PHYSTOP / PGSIZE];
static uchar pagemode[PHYSTOP / PGSIZE];

// 写时复制专用保留页：普通分配不能动用，保证内存耗尽时 fork 出的
// 进程仍然能完成第一次写。数量按 NCPU 放大以覆盖并发写。
#define COWRESERVE (16 * NCPU)
static struct {
  struct spinlock lock;
  struct run *freelist;
  int n;
} cowmem;

// 超级页默认关闭，通过 supercfg 系统调用显式开启，
// 这样默认内存行为与基础 xv6 一致。
int superpages_enabled = 0;

void
kinit()
{
  char *p;

  for (int i = 0; i < NCPU; i++)
    initlock(&kmems[i].lock, "kmem");
  initlock(&supermem.lock, "super");
  initlock(&cowmem.lock, "cowmem");

  for (p = (char *)PGROUNDUP((uint64)end); p + PGSIZE <= (char *)PHYSTOP;
       p += PGSIZE) {
    uint64 i = (uint64)p / PGSIZE;
    if ((uint64)p >= SUPER_START) {
      pagemode[i] = PG_SUPER;
    } else {
      pagemode[i] = PG_NORMAL;
      refcnt[i] = 0;
    }
  }

  // 按 CPU 轮流分配初始空闲页，避免所有页都落在 0 号 CPU 的链表上，
  // 让多核下的分配一开始就是本地的。
  {
    int c = 0;
    for (p = (char *)PGROUNDUP((uint64)end);
         p + PGSIZE <= (char *)SUPER_START; p += PGSIZE) {
      struct run *r = (struct run *)p;
      r->next = kmems[c].freelist;
      kmems[c].freelist = r;
      c = (c + 1) % NCPU;
    }
  }

  // 顶部区域切成 2MB 超级页，供内核大映射和用户大块内存使用。
  for (uint64 pa = SUPER_START; pa < PHYSTOP; pa += SUPERPGSIZE)
    superfree((void *)pa);
}

// 从其他 CPU 的空闲链表取一半页，返回链表头。
static struct run *
steal_pages(int c)
{
  for (int k = 1; k < NCPU; k++) {
    int v = (c + k) % NCPU;
    acquire(&kmems[v].lock);
    struct run *list = kmems[v].freelist;
    if (list) {
      int n = 0;
      for (struct run *q = list; q; q = q->next)
        n++;
      int take = n / 2;
      if (take < 1)
        take = 1;
      struct run *prev = 0, *cur = list;
      for (int i = 0; i < take; i++) {
        prev = cur;
        cur = cur->next;
      }
      if (prev)
        prev->next = 0;
      else
        list = 0;
      kmems[v].freelist = cur;
      release(&kmems[v].lock);
      return list;
    }
    release(&kmems[v].lock);
  }
  return 0;
}

void
kfree(void *pa)
{
  struct run *r;
  uint64 i;
  int c, old;

  if (((uint64)pa % PGSIZE) != 0 || (char *)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");
  if ((uint64)pa >= MEMSTOP && pagemode[(uint64)pa / PGSIZE] != PG_SPLIT)
    panic("kfree: superpage page");

  i = (uint64)pa / PGSIZE;
  if (pagemode[i] == PG_SUPER)
    panic("kfree: superpage page");

  old = __atomic_fetch_sub(&refcnt[i], 1, __ATOMIC_ACQ_REL);
  if (old > 1)
    return;
  if (old != 1)
    panic("kfree refcnt");
  __atomic_store_n(&refcnt[i], 0, __ATOMIC_RELEASE);

  memset(pa, 1, PGSIZE);
  r = (struct run *)pa;

  if (pagemode[i] == PG_COW) {
    acquire(&cowmem.lock);
    r->next = cowmem.freelist;
    cowmem.freelist = r;
    cowmem.n++;
    release(&cowmem.lock);
    return;
  }

  push_off();
  c = cpuid();
  acquire(&kmems[c].lock);
  r->next = kmems[c].freelist;
  kmems[c].freelist = r;
  release(&kmems[c].lock);
  pop_off();
}

void
krefinc(void *pa)
{
  if (((uint64)pa % PGSIZE) != 0 || (char *)pa < end || (uint64)pa >= PHYSTOP)
    panic("krefinc");
  uint64 i = (uint64)pa / PGSIZE;
  if (__atomic_fetch_add(&refcnt[i], 1, __ATOMIC_ACQ_REL) == 0)
    panic("krefinc");
}

int
krefcount(void *pa)
{
  if (((uint64)pa % PGSIZE) != 0 || (char *)pa < end || (uint64)pa >= PHYSTOP)
    return 0;
  return __atomic_load_n(&refcnt[(uint64)pa / PGSIZE], __ATOMIC_ACQUIRE);
}

void *
kalloc(void)
{
  struct run *r;
  int c;

  push_off();
  c = cpuid();

  acquire(&kmems[c].lock);
  r = kmems[c].freelist;
  if (r)
    kmems[c].freelist = r->next;
  release(&kmems[c].lock);

  if (r == 0) {
    struct run *list = steal_pages(c);
    if (list) {
      r = list;
      list = list->next;
      if (list) {
        struct run *t = list;
        while (t->next)
          t = t->next;
        acquire(&kmems[c].lock);
        t->next = kmems[c].freelist;
        kmems[c].freelist = list;
        release(&kmems[c].lock);
      }
    }
  }

  if (r) {
    __atomic_store_n(&refcnt[(uint64)r / PGSIZE], 1, __ATOMIC_RELEASE);
    memset((char *)r, 5, PGSIZE);
  }

  pop_off();
  return (void *)r;
}

// 把一部分空闲页转成写时复制保留页，在内存紧张前调用一次即可。
void
kcowreserve(void)
{
  for (int i = 0; i < COWRESERVE; i++) {
    void *pa = kalloc();
    if (pa == 0)
      return;
    struct run *r = (struct run *)pa;
    uint64 idx = (uint64)pa / PGSIZE;
    pagemode[idx] = PG_COW;
    __atomic_store_n(&refcnt[idx], 0, __ATOMIC_RELEASE);
    acquire(&cowmem.lock);
    r->next = cowmem.freelist;
    cowmem.freelist = r;
    cowmem.n++;
    release(&cowmem.lock);
  }
}

// 写时复制写失败前的最后来源：普通分配失败时从这里取页。
void *
kcowalloc(void)
{
  struct run *r;

  acquire(&cowmem.lock);
  r = cowmem.freelist;
  if (r) {
    cowmem.freelist = r->next;
    cowmem.n--;
  }
  release(&cowmem.lock);

  if (r) {
    __atomic_store_n(&refcnt[(uint64)r / PGSIZE], 1, __ATOMIC_RELEASE);
    memset((char *)r, 5, PGSIZE);
  }
  return (void *)r;
}

void *
superalloc(void)
{
  struct superrun *r;

  acquire(&supermem.lock);
  r = supermem.freelist;
  if (r) {
    supermem.freelist = r->next;
    supermem.nfree--;
  }
  release(&supermem.lock);

  if (r)
    memset((char *)r, 5, SUPERPGSIZE);
  return (void *)r;
}

void
superfree(void *pa)
{
  struct superrun *r;

  if (((uint64)pa % SUPERPGSIZE) != 0 || (uint64)pa < SUPER_START ||
      (uint64)pa >= PHYSTOP)
    panic("superfree");

  for (int i = 0; i < SUPERPGSIZE / PGSIZE; i++)
    pagemode[(uint64)pa / PGSIZE + i] = PG_SUPER;

  memset(pa, 1, SUPERPGSIZE);
  r = (struct superrun *)pa;

  acquire(&supermem.lock);
  r->next = supermem.freelist;
  supermem.freelist = r;
  supermem.nfree++;
  release(&supermem.lock);
}

// 超级页被拆成 4KB 页后，其物理页交回普通页管理，每页引用计数从 1 开始。
void
split_superpage(void *pa)
{
  uint64 i = (uint64)pa / PGSIZE;

  if (((uint64)pa % SUPERPGSIZE) != 0 || (uint64)pa < SUPER_START ||
      (uint64)pa >= PHYSTOP)
    panic("split_superpage");

  for (int k = 0; k < SUPERPGSIZE / PGSIZE; k++) {
    pagemode[i + k] = PG_SPLIT;
    __atomic_store_n(&refcnt[i + k], 1, __ATOMIC_RELEASE);
  }
}

uint64
freemem(void)
{
  uint64 n = 0;

  for (int c = 0; c < NCPU; c++) {
    acquire(&kmems[c].lock);
    for (struct run *r = kmems[c].freelist; r; r = r->next)
      n++;
    release(&kmems[c].lock);
  }

  acquire(&supermem.lock);
  n += supermem.nfree * (SUPERPGSIZE / PGSIZE);
  release(&supermem.lock);

  return n * PGSIZE;
}

uint64
nsuperfree(void)
{
  uint64 n;
  acquire(&supermem.lock);
  n = supermem.nfree;
  release(&supermem.lock);
  return n;
}

int
supercfg(int on)
{
  return __atomic_exchange_n(&superpages_enabled, on ? 1 : 0, __ATOMIC_ACQ_REL);
}
