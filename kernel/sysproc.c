#include "types.h"
#include "riscv.h"
#include "param.h"
#include "defs.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "sysinfo.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0; // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_mmap(void)
{
  uint64 addr, paddr;
  int length, prot, flags, fd, offset;
  struct file *f;

  argaddr(0, &addr);
  argint(1, &length);
  argint(2, &prot);
  argint(3, &flags);
  argint(4, &fd);
  argint(5, &offset);
  if (length <= 0 || offset < 0)
    return -1;
  if (fd < 0 || fd >= NOFILE || (f = myproc()->ofile[fd]) == 0)
    return -1;
  if (vma_mmap(myproc(), addr, (uint64)length, prot, flags, f,
               (uint64)offset, &paddr) < 0)
    return -1;
  return paddr;
}

uint64
sys_munmap(void)
{
  uint64 addr;
  int length;

  argaddr(0, &addr);
  argint(1, &length);
  if (length <= 0)
    return -1;
  return vma_munmap(myproc(), addr, (uint64)length);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if (t == SBRK_EAGER || n < 0) {
    if (growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if (addr + n < addr)
      return -1;
    if (addr + n > vma_lowest(myproc()))
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if (n < 0)
    n = 0;
  read_acquire(&tickslock);
  ticks0 = ticks;
  while (ticks - ticks0 < n) {
    if (killed(myproc())) {
      read_release(&tickslock);
      return -1;
    }
    sleep_prepare(&ticks);
    read_release(&tickslock);
    sleep();
    read_acquire(&tickslock);
  }
  read_release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  read_acquire(&tickslock);
  xticks = ticks;
  read_release(&tickslock);
  return xticks;
}

// 设置系统调用跟踪位图。
uint64
sys_trace(void)
{
  uint64 mask;
  struct proc *p = myproc();

  argaddr(0, &mask);
  p->trace_mask = mask;
  return 0;
}

// 配置沙箱：mask 中的系统调用被拒绝，path 为唯一放行的路径名。
// 限制只能收紧，不能通过再次调用解除。
uint64
sys_interpose(void)
{
  uint64 mask;
  char path[MAXPATH];
  struct proc *p = myproc();
  int active = (p->sandbox_mask != 0);

  argaddr(0, &mask);
  if (argstr(1, path, MAXPATH) < 0)
    return -1;

  if (!active) {
    p->sandbox_mask = mask;
    if (strncmp(path, "-", MAXPATH) == 0)
      p->sandbox_path[0] = 0;
    else
      safestrcpy(p->sandbox_path, path, sizeof(p->sandbox_path));
  } else {
    if (strncmp(path, "-", MAXPATH) == 0) {
      p->sandbox_path[0] = 0;
    } else if (p->sandbox_path[0] == 0 ||
               strncmp(path, p->sandbox_path, MAXPATH) != 0) {
      return -1;
    }
    p->sandbox_mask |= mask;
  }

  return 0;
}

// 设置定时器：每 ticks 个时钟滴答调用一次 handler。
uint64
sys_sigalarm(void)
{
  int ticks;
  uint64 handler;
  struct proc *p = myproc();

  argint(0, &ticks);
  argaddr(1, &handler);
  if (ticks < 0 || (ticks > 0 && handler >= UTOP))
    return -1;

  p->alarm_ticks = ticks;
  p->alarm_handler = handler;
  p->alarm_passed = 0;

  return 0;
}

// 从定时器处理函数返回，恢复被打断时的现场。
uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();

  if (p->alarm_active == 0)
    return -1;

  memmove(p->trapframe, p->saved_tf, sizeof(struct trapframe));
  p->alarm_active = 0;
  p->alarm_passed = 0;

  return p->trapframe->a0;
}

// 返回 va 处页表项的原始值，供用户态检查属性。
uint64
sys_pgpte(void)
{
  uint64 va;
  pte_t *pte = 0;

  argaddr(0, &va);
  if (va >= MAXVA)
    return 0;
  pte = pgpte(myproc()->pagetable, va);
  return pte ? (uint64)*pte : 0;
}

// 打印当前进程的页表映射关系图。
uint64
sys_vmprint(void)
{
  vmprint(myproc()->pagetable);
  return 0;
}

// 采集 len 个页面的访问位到用户缓冲区。
uint64
sys_pgaccess(void)
{
  uint64 start, maskaddr;
  int n;
  struct proc *p = myproc();
  uchar mask[128];

  argaddr(0, &start);
  argint(1, &n);
  argaddr(2, &maskaddr);

  if (n <= 0 || n > (int)sizeof(mask) * 8)
    return -1;
  start = PGROUNDDOWN(start);
  if (start >= MAXVA || (uint64)n * PGSIZE > MAXVA - start)
    return -1;

  memset(mask, 0, sizeof(mask));
  for (int i = 0; i < n; i++) {
    uint64 va = start + (uint64)i * PGSIZE;
    pte_t *pte = walk(p->pagetable, va, 0);

    if (pte == 0 || (*pte & PTE_V) == 0 || (*pte & PTE_U) == 0 ||
        (*pte & (PTE_R | PTE_W | PTE_X)) == 0)
      return -1;
    if (*pte & PTE_A)
      mask[i / 8] |= 1 << (i % 8);
  }

  if (copyout(p->pagetable, p->sz, maskaddr, (char *)mask, (n + 7) / 8) < 0)
    return -1;

  for (int i = 0; i < n; i++) {
    uint64 va = start + (uint64)i * PGSIZE;
    pte_t *pte = walk(p->pagetable, va, 0);
    if (pte && (*pte & PTE_V))
      *pte &= ~PTE_A;
  }
  sfence_vma();

  return 0;
}

// 统计内核页表里的 2MB 表项和 4KB 表项数量。
uint64
sys_ksupernpte(void)
{
  uint64 as, an, s = 0, n = 0;
  struct proc *p = myproc();

  argaddr(0, &as);
  argaddr(1, &an);
  kpgtbl_super_stats(&s, &n);

  if (copyout(p->pagetable, p->sz, as, (char *)&s, sizeof(uint64)) < 0)
    return -1;
  if (copyout(p->pagetable, p->sz, an, (char *)&n, sizeof(uint64)) < 0)
    return -1;
  return 0;
}

// 查询内核数据结构：空闲内存、进程数、空闲超级页、时钟滴答。
uint64
sys_sysinfo(void)
{
  uint64 addr;
  struct sysinfo info;

  argaddr(0, &addr);
  info.freemem = freemem();
  info.nproc = nproc();
  info.nsuperfree = nsuperfree();
  read_acquire(&tickslock);
  info.ticks = ticks;
  read_release(&tickslock);
  info.cpus = ncpu_online;

  if (copyout(myproc()->pagetable, myproc()->sz, addr, (char *)&info,
              sizeof(info)) < 0)
    return -1;
  return 0;
}

// 打印当前进程在内核里的调用栈。
uint64
sys_backtrace(void)
{
  backtrace();
  return 0;
}

// 开关超级页分配，返回旧值。
uint64
sys_supercfg(void)
{
  int on;

  argint(0, &on);
  return supercfg(on);
}

// 把共享信息页里的数据复制到用户缓冲区一份快照。
uint64
sys_kinfo(void)
{
  uint64 addr;
  struct kinfo snap;
  struct proc *p = myproc();

  argaddr(0, &addr);
  memset(&snap, 0, sizeof(snap));
  read_acquire(&tickslock);
  snap.ticks = ticks;
  read_release(&tickslock);
  snap.syscalls = p->kinfo->syscalls;
  snap.freemem = freemem();
  snap.nproc = nproc();
  snap.nsuperfree = nsuperfree();
  snap.cpus = ncpu_online;

  if (copyout(p->pagetable, p->sz, addr, (char *)&snap, sizeof(snap)) < 0)
    return -1;
  return 0;
}

// 设置当前进程的运行队列层，0 为最高优先级。
uint64
sys_setpriority(void)
{
  int prio;

  argint(0, &prio);
  return ksetpriority(prio);
}

uint64
sys_getpriority(void)
{
  return myproc()->prio;
}
