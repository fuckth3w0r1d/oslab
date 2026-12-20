#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"

static int loadseg(pde_t *, uint64, struct inode *, uint, uint);

// map ELF permissions to PTE permission bits.
int
flags2perm(int flags)
{
  int perm = 0;
  if (flags & 0x1)
    perm = PTE_X;
  if (flags & 0x2)
    perm |= PTE_W;
  return perm;
}

//
// the implementation of the exec() system call
//
int
kexec(char *path, char **argv)
{
  char *s, *last;
  int i;
  uint64 off;
  uint64 argc, sz = 0, sp, ustack[MAXARG], stackbase;
  uint64 load_base = 0, dyn_off = 0, dyn_filesz = 0;
  uint64 img_end, heap_start;
  struct elfhdr elf;
  struct inode *ip;
  struct proghdr ph;
  pagetable_t pagetable = 0, oldpagetable;
  struct proc *p = myproc();

  begin_op();

  // Open the executable file.
  if ((ip = namei(path)) == 0) {
    end_op();
    return -1;
  }
  ilock(ip);

  // Read the ELF header.
  if (readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
    goto bad;

  // Is this really an ELF file?
  if (elf.magic != ELF_MAGIC)
    goto bad;
  if (elf.type != ELF_ET_EXEC && elf.type != ELF_ET_DYN)
    goto bad;

  if ((pagetable = proc_pagetable(p)) == 0)
    goto bad;

  if (elf.type == ELF_ET_DYN) {
    load_base = ((krand64() & 0x3ffULL) + 1) * PGSIZE;
    sz = load_base;
  } else {
    load_base = 0;
    sz = 0;
  }

  // Load program into memory.
  for (i = 0, off = elf.phoff; i < elf.phnum; i++, off += sizeof(ph)) {
    if (readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
      goto bad;
    if (ph.type == ELF_PROG_DYNAMIC) {
      dyn_off = ph.off;
      dyn_filesz = ph.filesz;
      continue;
    }
    if (ph.type != ELF_PROG_LOAD)
      continue;
    if ((ph.flags & ELF_PROG_FLAG_WRITE) && (ph.flags & ELF_PROG_FLAG_EXEC))
      goto bad;
    if (ph.memsz < ph.filesz)
      goto bad;
    uint64 va = load_base + ph.vaddr;
    if (va < load_base)
      goto bad;
    if (va + ph.memsz < va)
      goto bad;
    if (va + ph.memsz >= UTOP)
      goto bad;
    if (va < sz)
      goto bad;
    if ((va % PGSIZE) != 0)
      goto bad;
    uint64 sz1;
    if ((sz1 = uvmalloc(pagetable, sz, va + ph.memsz,
                        flags2perm(ph.flags))) == 0)
      goto bad;
    sz = sz1;
    if (loadseg(pagetable, va, ip, ph.off, ph.filesz) < 0)
      goto bad;
  }

  if (load_base != 0 && dyn_filesz > 0) {
    uint64 rela_va = 0, rela_sz = 0, rela_ent = 0;
    int has_rela = 0;
    struct elf64_dyn dyn;
    for (uint64 doff = 0; doff + sizeof(dyn) <= dyn_filesz;
         doff += sizeof(dyn)) {
      if (readi(ip, 0, (uint64)&dyn, dyn_off + doff, sizeof(dyn)) !=
          sizeof(dyn))
        goto bad;
      if (dyn.d_tag == DT_NULL)
        break;
      if (dyn.d_tag == DT_RELA) {
        rela_va = dyn.d_val;
        has_rela = 1;
      } else if (dyn.d_tag == DT_RELASZ) {
        rela_sz = dyn.d_val;
      } else if (dyn.d_tag == DT_RELAENT) {
        rela_ent = dyn.d_val;
      }
    }
    if (rela_sz > 0) {
      if (!has_rela || rela_ent != sizeof(struct elf64_rela))
        goto bad;
      if ((rela_sz % sizeof(struct elf64_rela)) != 0)
        goto bad;
      uint64 rela_addr = load_base + rela_va;
      if (rela_addr < load_base || rela_addr + rela_sz < rela_addr ||
          rela_addr + rela_sz > sz)
        goto bad;
      struct elf64_rela rela;
      for (uint64 roff = 0; roff < rela_sz; roff += sizeof(rela)) {
        if (copyin(pagetable, sz, (char *)&rela, rela_addr + roff,
                   sizeof(rela)) < 0)
          goto bad;
        if (ELF64_R_TYPE(rela.r_info) != R_RISCV_RELATIVE)
          goto bad;
        uint64 target_va = load_base + rela.r_offset;
        if (target_va < load_base || target_va + sizeof(uint64) < target_va ||
            target_va + sizeof(uint64) > sz)
          goto bad;
        uint64 val = load_base + (uint64)rela.r_addend;
        if (copyout(pagetable, sz, target_va, (char *)&val, sizeof(val)) < 0)
          goto bad;
      }
    }
  }

  iunlockput(ip);
  end_op();
  ip = 0;

  img_end = sz;
  uint64 entry = load_base + elf.entry;
  if (entry < load_base || entry >= img_end)
    goto bad;
  pte_t *entry_pte = walk(pagetable, entry, 0);
  if (entry_pte == 0 ||
      (*entry_pte & (PTE_V | PTE_U | PTE_X)) != (PTE_V | PTE_U | PTE_X))
    goto bad;

  p = myproc();
  uint64 oldsz = p->sz;

  // Allocate some pages at the next page boundary.
  // Make the first inaccessible as a stack guard.
  // Use the rest as the user stack.
  sz = PGROUNDUP(sz);
  uint64 guard_va, stack_top;
  if (elf.type == ELF_ET_DYN) {
    uint64 stack_gap = ((krand64() & 0x3fULL) + 1) * PGSIZE;
    uint64 sp_off = (krand64() & 0x3fULL) * 16;
    uint64 heap_gap = (krand64() & 0x3fULL) * PGSIZE;
    guard_va = sz + stack_gap;
    stack_top = guard_va + (USERSTACK + 1) * PGSIZE;
    if (guard_va < sz || stack_top < guard_va ||
        stack_top + heap_gap < stack_top || stack_top + heap_gap >= UTOP)
      goto bad;
    if (uvmalloc(pagetable, guard_va, stack_top, PTE_W) == 0)
      goto bad;
    sz = stack_top + heap_gap;
    uvmclear(pagetable, guard_va);
    sp = stack_top - sp_off;
    stackbase = stack_top - USERSTACK * PGSIZE;
    heap_start = stack_top;
  } else {
    guard_va = sz;
    stack_top = guard_va + (USERSTACK + 1) * PGSIZE;
    if (stack_top < guard_va || stack_top >= UTOP)
      goto bad;
    if (uvmalloc(pagetable, guard_va, stack_top, PTE_W) == 0)
      goto bad;
    sz = stack_top;
    uvmclear(pagetable, guard_va);
    sp = stack_top;
    stackbase = stack_top - USERSTACK * PGSIZE;
    heap_start = stack_top;
  }

  // Copy argument strings into new stack, remember their
  // addresses in ustack[].
  for (argc = 0; argv[argc]; argc++) {
    uint64 len = strlen(argv[argc]) + 1;
    if (sp < stackbase || sp - stackbase < len)
      goto bad;
    sp -= len;
    sp -= sp % 16; // riscv sp must be 16-byte aligned
    if (sp < stackbase)
      goto bad;
    if (copyout(pagetable, sz, sp, argv[argc], len) < 0)
      goto bad;
    ustack[argc] = sp;
  }
  ustack[argc] = 0;

  // push a copy of ustack[], the array of argv[] pointers.
  uint64 ustack_bytes = (argc + 1) * sizeof(uint64);
  if (sp < stackbase || sp - stackbase < ustack_bytes)
    goto bad;
  sp -= ustack_bytes;
  sp -= sp % 16;
  if (sp < stackbase)
    goto bad;
  if (copyout(pagetable, sz, sp, (char *)ustack, ustack_bytes) < 0)
    goto bad;

  // a0 and a1 contain arguments to user main(argc, argv)
  // argc is returned via the system call return
  // value, which goes in a0.
  p->trapframe->a1 = sp;

  // Save program name for debugging.
  for (last = s = path; *s; s++)
    if (*s == '/')
      last = s + 1;
  safestrcpy(p->name, last, sizeof(p->name));

  uint64 guard = krand64() & ~0xffULL;
  if (guard == 0)
    guard = 0x595a4b3c2d1e0f00ULL;

  // Commit to the user image.
  oldpagetable = p->pagetable;
  p->pagetable = pagetable;
  p->sz = sz;
  p->heap_start = heap_start;
  p->usyscall->stack_guard = guard;
  p->trapframe->epc = entry; // initial program counter = ulib.c:start()
  p->trapframe->sp = sp;     // initial stack pointer
  p->alarm_ticks = 0;
  p->alarm_handler = 0;
  p->alarm_passed = 0;
  p->alarm_active = 0;
  proc_freepagetable(oldpagetable, oldsz);

  return argc; // this ends up in a0, the first argument to main(argc, argv)

bad:
  if (pagetable)
    proc_freepagetable(pagetable, sz);
  if (ip) {
    iunlockput(ip);
    end_op();
  }
  return -1;
}

// Load an ELF program segment into pagetable at virtual address va.
// va must be page-aligned
// and the pages from va to va+sz must already be mapped.
// Returns 0 on success, -1 on failure.
static int
loadseg(pagetable_t pagetable, uint64 va, struct inode *ip, uint offset,
        uint sz)
{
  uint i, n;
  uint64 pa;

  for (i = 0; i < sz; i += PGSIZE) {
    pa = walkaddr(pagetable, va + i);
    if (pa == 0)
      panic("loadseg: address should exist");
    if (sz - i < PGSIZE)
      n = sz - i;
    else
      n = PGSIZE;
    if (readi(ip, 0, (uint64)pa, offset + i, n) != n)
      return -1;
  }

  return 0;
}
