#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"

/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[]; // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// 2MB 叶表项（megapage）在 Sv39 中位于第 1 级。
#define SUPERALIGNED(a) (((a) % SUPERPGSIZE) == 0)

// 把一段内核地址映射成 2MB 页；未对齐或不足 2MB 的部分退回 4KB 页。
static void
kvmmap_super(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  uint64 a = va;
  uint64 end = va + sz;

  while (a < end) {
    uint64 next = SUPERPGROUNDUP(a);
    if (next <= a)
      next = a + SUPERPGSIZE;
    if (next > end)
      next = end;
    if (SUPERALIGNED(a) && SUPERALIGNED(pa) && next - a == SUPERPGSIZE)
      kvmmap(kpgtbl, a, pa, SUPERPGSIZE, perm);
    else
      kvmmap(kpgtbl, a, pa, next - a, perm);
    pa += next - a;
    a = next;
  }
}

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t)kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

  // PLIC
  kvmmap_super(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // CLINT，供读写锁测试从机器模式抢占目标 hart。
  kvmmap(kpgtbl, CLINT_BASE, CLINT_BASE, PGSIZE, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext - KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of, 尽量用 2MB 页。
  kvmmap_super(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP - (uint64)etext,
               PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);

  return kpgtbl;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if (mappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
//
// 遇到 2MB 叶表项时直接返回该表项，由调用者按超级页处理。
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if (va >= MAXVA)
    panic("walk");

  for (int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if (*pte & PTE_V) {
      if (PTE_LEAF(*pte))
        return pte;
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if (!alloc || (pagetable = (pde_t *)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// 返回 va 所在 2MB 叶表项的指针，不是超级页则返回 0。
static pte_t *
superpte(pagetable_t pagetable, uint64 va)
{
  pte_t *pte = &pagetable[PX(2, va)];

  if ((*pte & PTE_V) == 0 || PTE_LEAF(*pte))
    return 0;
  pte = &((pte_t *)PTE2PA(*pte))[PX(1, va)];
  if ((*pte & PTE_V) == 0 || PTE_LEAF(*pte) == 0)
    return 0;
  return pte;
}

int
superpage_at(pagetable_t pagetable, uint64 va)
{
  return superpte(pagetable, va) != 0;
}

// 2MB 区域是否还没有任何页表项，只有此时才能整块映射成超级页。
static int
super_region_blank(pagetable_t pagetable, uint64 va)
{
  pte_t pte = pagetable[PX(2, va)];

  if ((pte & PTE_V) == 0)
    return 1;
  if (PTE_LEAF(pte))
    return 0;
  return (((pte_t *)PTE2PA(pte))[PX(1, va)] & PTE_V) == 0;
}

// 建立 2MB 映射所需的第 2 级页表页。
static pte_t *
walksuper(pagetable_t pagetable, uint64 va, int alloc)
{
  pte_t *pte = &pagetable[PX(2, va)];

  if ((*pte & PTE_V) == 0) {
    if (!alloc)
      return 0;
    pagetable_t child = (pagetable_t)kalloc();
    if (child == 0)
      return 0;
    memset(child, 0, PGSIZE);
    *pte = PA2PTE(child) | PTE_V;
  }
  return &((pte_t *)PTE2PA(*pte))[PX(1, va)];
}

// 把 2MB 超级页拆成 512 个 4KB 页，内容保持不变。
static int
uvmdemote(pagetable_t pagetable, uint64 va)
{
  pte_t *pte, *l0;
  uint64 pa, flags;

  va = SUPERPGROUNDDOWN(va);
  pte = superpte(pagetable, va);
  if (pte == 0)
    return 0;

  if ((l0 = (pte_t *)kalloc()) == 0)
    return -1;
  memset(l0, 0, PGSIZE);

  pa = PTE2PA(*pte);
  flags = PTE_FLAGS(*pte) & ~PTE_V;
  for (int i = 0; i < 512; i++)
    l0[i] = PA2PTE(pa + i * PGSIZE) | flags | PTE_V;

  split_superpage((void *)pa);
  *pte = PA2PTE(l0) | PTE_V;
  return 0;
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if (va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if (pte == 0)
    return 0;
  if ((*pte & PTE_V) == 0)
    return 0;
  if ((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  if (superpte(pagetable, va) != 0)
    pa += PGROUNDDOWN(va) & (SUPERPGSIZE - 1);
  return pa;
}

// 打印页表映射关系，供 vmprint 系统调用使用。
static void
vmprint_walk(pagetable_t pagetable, int level, uint64 va)
{
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) == 0)
      continue;

    for (int j = 0; j < 3 - level; j++)
      printk(" ..");

    uint64 cur = va | ((uint64)i << PXSHIFT(level));
    printk("%p: pte %p pa %p", (void *)cur, (void *)pte, (void *)PTE2PA(pte));
    if (PTE_LEAF(pte)) {
      printk(" ");
      if (pte & PTE_R)
        printk("R");
      if (pte & PTE_W)
        printk("W");
      if (pte & PTE_X)
        printk("X");
      if (pte & PTE_U)
        printk("U");
    }
    printk("\n");

    if (level > 0 && PTE_LEAF(pte) == 0)
      vmprint_walk((pagetable_t)PTE2PA(pte), level - 1, cur);
  }
}

void
vmprint(pagetable_t pagetable)
{
  printk("page table %p\n", pagetable);
  vmprint_walk(pagetable, 2, 0);
}

pte_t *
pgpte(pagetable_t pagetable, uint64 va)
{
  return walk(pagetable, va, 0);
}

// 统计内核页表里的 2MB 叶表项与 4KB 叶表项数量。
static void
count_leaf(pagetable_t pagetable, int level, uint64 *nsuper, uint64 *n4k)
{
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) == 0)
      continue;
    if (PTE_LEAF(pte)) {
      if (level > 0)
        (*nsuper)++;
      else
        (*n4k)++;
    } else if (level > 0) {
      count_leaf((pagetable_t)PTE2PA(pte), level - 1, nsuper, n4k);
    }
  }
}

void
kpgtbl_super_stats(uint64 *nsuper, uint64 *n4k)
{
  *nsuper = 0;
  *n4k = 0;
  count_leaf(kernel_pagetable, 2, nsuper, n4k);
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if ((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if (size == 0)
    panic("mappages: size");

  if (size == SUPERPGSIZE && SUPERALIGNED(va) && SUPERALIGNED(pa)) {
    if ((pte = walksuper(pagetable, va, 1)) == 0)
      return -1;
    if (*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    return 0;
  }

  a = va;
  last = va + size - PGSIZE;
  for (;;) {
    if ((pte = walk(pagetable, a, 1)) == 0)
      return -1;
    if (*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if (a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t)kalloc();
  if (pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory.
// 超级页要么整块释放，要么先拆成 4KB 页再逐页释放。
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a, end;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  end = va + npages * PGSIZE;
  for (a = va; a < end; a += PGSIZE) {
    if (superpage_at(pagetable, a)) {
      if (SUPERALIGNED(a) && a + SUPERPGSIZE <= end) {
        pte = superpte(pagetable, a);
        if (do_free)
          superfree((void *)PTE2PA(*pte));
        *pte = 0;
        a += SUPERPGSIZE - PGSIZE;
        continue;
      }
      if (uvmdemote(pagetable, a) < 0)
        panic("uvmunmap: demote");
    }
    if ((pte = walk(pagetable, a, 0)) == 0)
      continue;
    if ((*pte & PTE_V) == 0)
      continue;
    if (do_free) {
      uint64 pa = PTE2PA(*pte);
      kfree((void *)pa);
    }
    *pte = 0;
  }
}

// Allocate PTEs and physical memory to grow process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
// 允许时用 2MB 页满足对齐的大块增长。
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;
  int sz;

  if (newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for (a = oldsz; a < newsz;) {
    sz = PGSIZE;
    mem = 0;
    if (__atomic_load_n(&superpages_enabled, __ATOMIC_ACQUIRE) &&
        SUPERALIGNED(a) && a + SUPERPGSIZE <= newsz &&
        super_region_blank(pagetable, a)) {
      mem = superalloc();
      if (mem)
        sz = SUPERPGSIZE;
    }
    if (mem == 0)
      mem = kalloc();
    if (mem == 0) {
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, sz);
    if (mappages(pagetable, a, sz, (uint64)mem, PTE_R | PTE_U | xperm) != 0) {
      if (sz == SUPERPGSIZE)
        superfree(mem);
      else
        kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    a += sz;
  }
  return newsz;
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if (newsz >= oldsz)
    return oldsz;

  if (PGROUNDUP(newsz) < PGROUNDUP(oldsz)) {
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) && (pte & (PTE_R | PTE_W | PTE_X)) == 0) {
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if (pte & PTE_V) {
      panic("freewalk: leaf");
    }
  }
  kfree((void *)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if (sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz) / PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// 采用写时复制：两侧都把页标记为只读并携带 PTE_COW，物理页引用计数加一。
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;
  uint flags;

  for (i = 0; i < sz; i += PGSIZE) {
    if ((pte = walk(old, i, 0)) == 0)
      continue; // page table entry hasn't been allocated
    if ((*pte & PTE_V) == 0)
      continue; // physical page hasn't been allocated
    if (superpte(old, i) != 0) {
      // 还有空闲大页就整块复制，父子各持一份，双方都保留 2MB 映射；
      // 大页用尽时退回 4KB 页再做写时复制。
      uint64 mem2 = (uint64)superalloc();
      if (mem2 != 0) {
        memmove((void *)mem2, (void *)PTE2PA(*pte), SUPERPGSIZE);
        if (mappages(new, i, SUPERPGSIZE, mem2, PTE_FLAGS(*pte)) != 0) {
          superfree((void *)mem2);
          goto err;
        }
        i += SUPERPGSIZE - PGSIZE;
        continue;
      }
      if (uvmdemote(old, i) < 0)
        goto err;
      pte = walk(old, i, 0);
    }
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if ((flags & (PTE_W | PTE_U)) == (PTE_W | PTE_U))
      flags = (flags & ~PTE_W) | PTE_COW;
    if (mappages(new, i, PGSIZE, pa, flags) != 0)
      goto err;
    *pte = PA2PTE(pa) | flags;
    krefinc((void *)pa);
  }
  sfence_vma();
  return 0;

err:
  sfence_vma();
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;

  pte = walk(pagetable, va, 0);
  if (pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 psz, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while (len > 0) {
    va0 = PGROUNDDOWN(dstva);
    if (va0 >= MAXVA)
      return -1;

    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0) {
      if ((pa0 = vmfault(pagetable, psz, va0, 0)) == 0) {
        return -1;
      }
    }

    // 内核与用户共享的页面属于内核数据，用户写入一律拒绝。
    if (va0 >= KINFO && va0 < TRAMPOLINE)
      return -1;

    pte = walk(pagetable, va0, 0);
    // forbid copyout over read-only user text pages.
    if ((*pte & PTE_W) == 0) {
      if ((*pte & PTE_COW) == 0)
        return -1;
      if ((pa0 = vmfault(pagetable, psz, va0, 0)) == 0)
        return -1;
    }

    n = PGSIZE - (dstva - va0);
    if (n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    // 内核写入不经过用户态 store，需要手动置脏，供 MAP_SHARED
    // 写回时识别；对普通匿名页置脏位没有副作用。
    *pte |= PTE_D;

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, uint64 psz, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  while (len > 0) {
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0) {
      if ((pa0 = vmfault(pagetable, psz, va0, 1)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if (n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, uint64 psz, char *dst, uint64 srcva,
          uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while (got_null == 0 && max > 0) {
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0) {
      if ((pa0 = vmfault(pagetable, psz, va0, 1)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if (n > max)
      n = max;

    char *p = (char *)(pa0 + (srcva - va0));
    while (n > 0) {
      if (*p == '\0') {
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if (got_null) {
    return 0;
  } else {
    return -1;
  }
}

// allocate and map user memory if process is referencing a page
// that was lazily allocated in sys_sbrk().
// 对写时复制的页，在写入时复制出私有副本。
// returns 0 if va is invalid or already mapped, or if
// out of physical memory, and physical address if successful.
uint64
vmfault(pagetable_t pagetable, uint64 psz, uint64 va, int read)
{
  uint64 mem, pa, flags;
  pte_t *pte;
  struct proc *p;

  // 当前进程的 VMA 页由文件按需装入；exec 为尚不存在的新地址空间
  // 准备栈时使用另一张页表，不能走当前进程的 VMA。
  p = myproc();
  if (p != 0 && p->pagetable == pagetable) {
    struct vma *v = vma_find(p, va);
    if (v != 0)
      return vmafault(p, v, va, read);
  }

  if (va >= psz)
    return 0;
  va = PGROUNDDOWN(va);

  pte = walk(pagetable, va, 0);
  if (pte != 0 && (*pte & PTE_V)) {
    if ((*pte & PTE_COW) == 0 || (*pte & PTE_U) == 0 || read ||
        superpte(pagetable, va) != 0)
      return 0;
    pa = PTE2PA(*pte);
    flags = (PTE_FLAGS(*pte) | PTE_W) & ~PTE_COW;
    if (krefcount((void *)pa) == 1) {
      *pte = PA2PTE(pa) | flags;
      sfence_vma();
      return pa;
    }
    if ((mem = (uint64)kalloc()) == 0)
      if ((mem = (uint64)kcowalloc()) == 0)
        return 0;
    memmove((void *)mem, (void *)pa, PGSIZE);
    *pte = PA2PTE(mem) | flags;
    sfence_vma();
    kfree((void *)pa);
    return mem;
  }

  mem = (uint64)kalloc();
  if (mem == 0)
    return 0;
  memset((void *)mem, 0, PGSIZE);
  if (mappages(pagetable, va, PGSIZE, mem, PTE_W | PTE_U | PTE_R) != 0) {
    kfree((void *)mem);
    return 0;
  }
  return mem;
}

int
ismapped(pagetable_t pagetable, uint64 va)
{
  pte_t *pte = walk(pagetable, va, 0);
  if (pte == 0) {
    return 0;
  }
  if (*pte & PTE_V) {
    return 1;
  }
  return 0;
}
