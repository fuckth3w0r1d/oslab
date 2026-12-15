// 虚拟内存区域（VMA）与文件映射。
// mmap 只登记 VMA 并增加文件引用；物理页在首次访问缺页时分配并读入。
// MAP_SHARED 的脏页在 munmap/exit 时写回；MAP_PRIVATE 用 COW 与源文件隔离。

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "fcntl.h"
#include "proc.h"
#include "defs.h"

static uint64
vma_end(struct vma *v)
{
  return v->addr + v->length;
}

static struct vma *
vma_free_slot(struct proc *p)
{
  for (int i = 0; i < MAXVMA; i++)
    if (p->vmas[i].used == 0)
      return &p->vmas[i];
  return 0;
}

struct vma *
vma_find(struct proc *p, uint64 va)
{
  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    if (v->used && va >= v->addr && va < v->addr + v->length)
      return v;
  }
  return 0;
}

// 返回所有 VMA 中最低的起始地址（没有映射时返回 UTOP），
// 供 sbrk 判断堆能否继续向上增长，避免与文件映射重叠。
uint64
vma_lowest(struct proc *p)
{
  uint64 low = UTOP;

  for (int i = 0; i < MAXVMA; i++)
    if (p->vmas[i].used && p->vmas[i].addr < low)
      low = p->vmas[i].addr;
  return low;
}

// 从 UTOP 向下找一段能容纳 length 的空闲虚拟地址。
static uint64
vma_find_addr(struct proc *p, uint64 length)
{
  uint64 top = UTOP;
  uint64 floor = PGROUNDUP(p->sz);

  while (length <= top) {
    uint64 start = top - length;
    struct vma *hit = 0;

    if (start < floor)
      return 0;
    for (int i = 0; i < MAXVMA; i++) {
      struct vma *v = &p->vmas[i];
      if (!v->used)
        continue;
      if (v->addr < top && vma_end(v) > start) {
        hit = v;
        break;
      }
    }
    if (hit == 0)
      return start;
    top = hit->addr;
  }
  return 0;
}

// 文件映射需要普通文件；按需装入时内核还要读取文件内容。
static int
vma_file_ok(struct file *f, int prot, int flags)
{
  if (f == 0 || f->type != FD_INODE || f->ip == 0)
    return 0;
  if (f->ip->type != T_FILE)
    return 0;
  if (!f->readable)
    return 0;
  if ((flags & MAP_SHARED) && (prot & PROT_WRITE) && !f->writable)
    return 0;
  return 1;
}

int
vma_mmap(struct proc *p, uint64 addr_hint, uint64 length, int prot,
         int flags, struct file *f, uint64 offset, uint64 *out)
{
  struct vma *v;
  uint64 len, addr, maxsize;

  // xv6 的 mmap 实验约定 addr 提示为 0，这里始终由内核选择地址。
  (void)addr_hint;
  if (length == 0 || length > UTOP)
    return -1;
  len = PGROUNDUP(length);
  if (len < length || len == 0)
    return -1;
  if ((offset % PGSIZE) != 0)
    return -1;
  if ((prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) != 0)
    return -1;
  if ((flags & ~(MAP_SHARED | MAP_PRIVATE)) != 0)
    return -1;
  if ((flags & (MAP_SHARED | MAP_PRIVATE)) != MAP_SHARED &&
      (flags & (MAP_SHARED | MAP_PRIVATE)) != MAP_PRIVATE)
    return -1;
  if (!vma_file_ok(f, prot, flags))
    return -1;

  maxsize = (uint64)MAXFILE * BSIZE;
  if (offset > maxsize || len > maxsize - offset)
    return -1;
  if ((v = vma_free_slot(p)) == 0)
    return -1;
  if ((addr = vma_find_addr(p, len)) == 0)
    return -1;

  filedup(f);
  v->used = 1;
  v->addr = addr;
  v->length = len;
  v->prot = prot;
  v->flags = flags;
  v->offset = offset;
  v->file = f;
  if (out)
    *out = addr;
  return 0;
}

static int
vma_write_page(struct file *f, uint64 offset, uint64 pa, uint64 n)
{
  uint nbytes = (uint)n;
  int r;

  begin_op();
  ilock(f->ip);
  // 与普通文件视图保持一致：映射最后一个不足一页的部分不能把文件
  // 悄悄扩展到页边界，也不能把超过当前 EOF 的字节写进文件。
  if (offset >= f->ip->size) {
    nbytes = 0;
    r = 0;
  } else {
    if (nbytes > f->ip->size - (uint)offset)
      nbytes = f->ip->size - (uint)offset;
    r = writei(f->ip, 0, pa, (uint)offset, nbytes);
  }
  iunlock(f->ip);
  end_op();
  return r == (int)nbytes ? 0 : -1;
}

// 将 [start, end) 中 MAP_SHARED 的脏页写回文件。
static int
vma_writeback(pagetable_t pt, struct vma *v, uint64 start, uint64 end)
{
  int err = 0;

  if ((v->flags & MAP_SHARED) == 0)
    return 0;
  for (uint64 a = start; a < end; a += PGSIZE) {
    pte_t *pte = walk(pt, a, 0);
    uint64 pa, n, off;

    if (pte == 0 || (*pte & PTE_V) == 0 || (*pte & PTE_U) == 0)
      continue;
    if ((*pte & PTE_D) == 0)
      continue;
    pa = PTE2PA(*pte);
    n = end - a;
    if (n > PGSIZE)
      n = PGSIZE;
    off = v->offset + (a - v->addr);
    if (vma_write_page(v->file, off, pa, n) < 0)
      err = -1;
  }
  return err;
}

// 处理 VMA 内的缺页：首次访问时从文件装入数据，并在私有映射写入时
// 通过 COW 复制出一页，保证修改不会落到源文件。
uint64
vmafault(struct proc *p, struct vma *v, uint64 va, int read)
{
  pte_t *pte;
  uint64 pa, mem, flags, off;

  // RISC-V 要求 PTE_W 必须与 PTE_R 同时置位，因此可写映射同样允许读。
  if (read) {
    if ((v->prot & (PROT_READ | PROT_WRITE)) == 0)
      return 0;
  } else if ((v->prot & PROT_WRITE) == 0) {
    return 0;
  }

  va = PGROUNDDOWN(va);
  pte = walk(p->pagetable, va, 0);
  if (pte != 0 && (*pte & PTE_V)) {
    // 只有私有可写映射的 COW 页能在“已映射”状态下再次缺页。
    if ((v->flags & MAP_PRIVATE) == 0 || (*pte & PTE_COW) == 0 ||
        (*pte & PTE_U) == 0 || read)
      return 0;
    pa = PTE2PA(*pte);
    if ((mem = (uint64)kalloc()) == 0)
      if ((mem = (uint64)kcowalloc()) == 0)
        return 0;
    memmove((void *)mem, (void *)pa, PGSIZE);
    flags = (PTE_FLAGS(*pte) | PTE_W | PTE_R) & ~(PTE_COW | PTE_D);
    *pte = PA2PTE(mem) | flags;
    sfence_vma();
    kfree((void *)pa);
    return mem;
  }

  if ((mem = (uint64)kalloc()) == 0)
    return 0;
  memset((void *)mem, 0, PGSIZE);
  off = v->offset + (va - v->addr);
  {
    struct inode *ip = v->file->ip;
    int held = holdingsleep(&ip->lock);
    int n;

    // 如果缺页发生在以同一 inode 为目标的 read/write 内部（例如
    // read(fd, 映射地址, n)），调用者已经持有该 inode 的锁，不能重复加锁。
    if (!held)
      ilock(ip);
    n = readi(ip, 0, mem, (uint)off, PGSIZE);
    if (!held)
      iunlock(ip);
    if (n < 0) {
      kfree((void *)mem);
      return 0;
    }
  }

  flags = PTE_U | PTE_R;
  if (v->prot & PROT_WRITE) {
    if (v->flags & MAP_SHARED)
      flags |= PTE_W;
    else
      flags |= PTE_COW;
  }
  if (v->prot & PROT_EXEC)
    flags |= PTE_X;
  if (mappages(p->pagetable, va, PGSIZE, mem, flags) != 0) {
    kfree((void *)mem);
    return 0;
  }
  return mem;
}

// 在进入会持有文件系统锁的 read/write 之前，先把用户缓冲区里属于 VMA
// 的页按需装入。否则文件读写在持有 inode/buffer 锁时缺页，可能递归获取
// 同一把锁而死锁。非 VMA 页保持原有的惰性分配路径。
int
vma_prefault(struct proc *p, uint64 addr, uint64 len, int write)
{
  uint64 va, end;

  if (len == 0)
    return 0;
  if (addr >= MAXVA || len > MAXVA - addr)
    return -1;
  end = addr + len;
  for (va = PGROUNDDOWN(addr); va < end; va += PGSIZE) {
    struct vma *v = vma_find(p, va);
    pte_t *pte;

    if (v == 0)
      continue;
    if (write) {
      if ((v->prot & PROT_WRITE) == 0)
        return -1;
    } else if ((v->prot & (PROT_READ | PROT_WRITE)) == 0) {
      return -1;
    }

    pte = walk(p->pagetable, va, 0);
    if (pte != 0 && (*pte & PTE_V)) {
      if (!write || (*pte & PTE_W) != 0)
        continue;
      if ((*pte & PTE_COW) == 0)
        return -1;
      if (vmafault(p, v, va, 0) == 0)
        return -1;
      pte = walk(p->pagetable, va, 0);
      if (pte == 0 || (*pte & PTE_W) == 0)
        return -1;
      continue;
    }

    if (vmafault(p, v, va, write ? 0 : 1) == 0)
      return -1;
    if (write) {
      pte = walk(p->pagetable, va, 0);
      if (pte == 0 || (*pte & PTE_V) == 0)
        return -1;
      if ((*pte & PTE_W) == 0) {
        if ((*pte & PTE_COW) == 0)
          return -1;
        if (vmafault(p, v, va, 0) == 0)
          return -1;
        pte = walk(p->pagetable, va, 0);
        if (pte == 0 || (*pte & PTE_W) == 0)
          return -1;
      }
    }
  }
  return 0;
}

int
vma_munmap(struct proc *p, uint64 addr, uint64 length)
{
  uint64 len, end;
  int free_slots = 0;
  int splits = 0;
  int err = 0;

  if (length == 0 || (addr % PGSIZE) != 0 || addr >= UTOP)
    return -1;
  if (length > UTOP - addr)
    return -1;
  len = PGROUNDUP(length);
  if (len > UTOP - addr)
    return -1;
  end = addr + len;

  // 中间挖洞需要为右半段额外分配一个 VMA。先检查空闲槽位，避免
  // 解除映射进行到一半才发现无法拆分。
  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    if (!v->used) {
      free_slots++;
      continue;
    }
    if (v->addr < addr && vma_end(v) > end)
      splits++;
  }
  if (splits > free_slots)
    return -1;

  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    uint64 vstart, vend, ustart, uend;

    if (!v->used)
      continue;
    vstart = v->addr;
    vend = vma_end(v);
    if (vend <= addr || vstart >= end)
      continue;
    ustart = vstart > addr ? vstart : addr;
    uend = vend < end ? vend : end;

    if (vma_writeback(p->pagetable, v, ustart, uend) < 0)
      err = -1;
    uvmunmap(p->pagetable, ustart, (uend - ustart) / PGSIZE, 1);

    if (vstart < addr && vend > end) {
      struct vma *nv = vma_free_slot(p);
      if (nv == 0)
        panic("vma_munmap: no free slot");
      *nv = *v;
      nv->addr = end;
      nv->length = vend - end;
      nv->offset = v->offset + (end - vstart);
      nv->file = filedup(v->file);
      v->length = addr - vstart;
    } else if (vstart < addr) {
      v->length = addr - vstart;
    } else if (vend > end) {
      v->addr = end;
      v->length = vend - end;
      v->offset += end - vstart;
    } else {
      fileclose(v->file);
      memset(v, 0, sizeof(*v));
    }
  }
  sfence_vma();
  return err;
}

// 进程退出或 exec 时释放全部映射：先写回共享脏页，再解除页表映射，
// 最后释放 VMA 持有的文件引用。
void
vma_cleanup(struct proc *p, pagetable_t pt)
{
  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    if (!v->used)
      continue;
    vma_writeback(pt, v, v->addr, vma_end(v));
    uvmunmap(pt, v->addr, v->length / PGSIZE, 1);
    fileclose(v->file);
    memset(v, 0, sizeof(*v));
  }
  sfence_vma();
}

static int
vma_fork_page(pagetable_t old, pagetable_t new, uint64 va, int shared)
{
  pte_t *pte;
  uint64 pa, flags, nflags;

  pte = walk(old, va, 0);
  if (pte == 0 || (*pte & PTE_V) == 0 || (*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  flags = PTE_FLAGS(*pte);

  if (shared) {
    // 共享映射必须继续共享物理页，父子都能直接写入；子进程的页
    // 从“干净”状态开始，之后由它自己的写入重新置脏。
    nflags = flags & ~PTE_D;
    if (mappages(new, va, PGSIZE, pa, nflags) < 0)
      return -1;
    krefinc((void *)pa);
    return 0;
  }

  if ((flags & (PTE_W | PTE_U)) == (PTE_W | PTE_U)) {
    // 私有可写页：父子两侧都改为 COW，第一次写入时再复制。
    flags = (flags & ~PTE_W) | PTE_COW;
    nflags = flags & ~PTE_D;
    if (mappages(new, va, PGSIZE, pa, nflags) < 0)
      return -1;
    *pte = PA2PTE(pa) | flags;
    krefinc((void *)pa);
    return 0;
  }

  nflags = flags & ~PTE_D;
  if (mappages(new, va, PGSIZE, pa, nflags) < 0)
    return -1;
  krefinc((void *)pa);
  return 0;
}

// fork 时复制 VMA 元数据和已按需装入的页：MAP_SHARED 共享物理页，
// MAP_PRIVATE 通过 COW 共享，尚未装入的页继续由子进程按需缺页。
int
vma_fork(struct proc *p, struct proc *np)
{
  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    if (!v->used)
      continue;
    for (uint64 a = v->addr; a < vma_end(v); a += PGSIZE) {
      if (vma_fork_page(p->pagetable, np->pagetable, a,
                        (v->flags & MAP_SHARED) != 0) < 0)
        goto bad;
    }
  }
  for (int i = 0; i < MAXVMA; i++) {
    if (p->vmas[i].used) {
      np->vmas[i] = p->vmas[i];
      np->vmas[i].file = filedup(p->vmas[i].file);
    }
  }
  sfence_vma();
  return 0;

bad:
  for (int i = 0; i < MAXVMA; i++) {
    struct vma *v = &p->vmas[i];
    if (v->used)
      uvmunmap(np->pagetable, v->addr, v->length / PGSIZE, 1);
  }
  sfence_vma();
  return -1;
}
