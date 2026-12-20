#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "stat.h"

// Fetch the uint64 at addr from the current process.
int
fetchaddr(uint64 addr, uint64 *ip)
{
  struct proc *p = myproc();
  if (addr >= p->sz ||
      addr + sizeof(uint64) > p->sz) // both tests needed, in case of overflow
    return -1;
  if (copyin(p->pagetable, p->sz, (char *)ip, addr, sizeof(*ip)) != 0)
    return -1;
  return 0;
}

// Fetch the nul-terminated string at addr from the current process.
// Returns length of string, not including nul, or -1 for error.
int
fetchstr(uint64 addr, char *buf, int max)
{
  struct proc *p = myproc();
  if (copyinstr(p->pagetable, p->sz, buf, addr, max) < 0)
    return -1;
  return strlen(buf);
}

static uint64
argraw(int n)
{
  struct proc *p = myproc();
  switch (n) {
  case 0:
    return p->trapframe->a0;
  case 1:
    return p->trapframe->a1;
  case 2:
    return p->trapframe->a2;
  case 3:
    return p->trapframe->a3;
  case 4:
    return p->trapframe->a4;
  case 5:
    return p->trapframe->a5;
  }
  panic("argraw");
  return -1;
}

// Fetch the nth 32-bit system call argument.
void
argint(int n, int *ip)
{
  *ip = argraw(n);
}

// Retrieve an argument as a pointer.
// Doesn't check for legality, since
// copyin/copyout will do that.
void
argaddr(int n, uint64 *ip)
{
  *ip = argraw(n);
}

// Fetch the nth word-sized system call argument as a null-terminated string.
// Copies into buf, at most max.
// Returns string length if OK (not including nul), -1 if error.
int
argstr(int n, char *buf, int max)
{
  uint64 addr;
  argaddr(n, &addr);
  return fetchstr(addr, buf, max);
}

// Prototypes for the functions that handle system calls.
extern uint64 sys_fork(void);
extern uint64 sys_exit(void);
extern uint64 sys_wait(void);
extern uint64 sys_pipe(void);
extern uint64 sys_read(void);
extern uint64 sys_kill(void);
extern uint64 sys_exec(void);
extern uint64 sys_fstat(void);
extern uint64 sys_chdir(void);
extern uint64 sys_dup(void);
extern uint64 sys_getpid(void);
extern uint64 sys_sbrk(void);
extern uint64 sys_pause(void);
extern uint64 sys_uptime(void);
extern uint64 sys_open(void);
extern uint64 sys_write(void);
extern uint64 sys_mknod(void);
extern uint64 sys_unlink(void);
extern uint64 sys_link(void);
extern uint64 sys_mkdir(void);
extern uint64 sys_close(void);
extern uint64 sys_sync(void);
extern uint64 sys_trace(void);
extern uint64 sys_interpose(void);
extern uint64 sys_sigalarm(void);
extern uint64 sys_sigreturn(void);
extern uint64 sys_symlink(void);
extern uint64 sys_pgpte(void);
extern uint64 sys_vmprint(void);
extern uint64 sys_rwlktest(void);
extern uint64 sys_pgaccess(void);
extern uint64 sys_ksupernpte(void);
extern uint64 sys_sysinfo(void);
extern uint64 sys_backtrace(void);
extern uint64 sys_supercfg(void);
extern uint64 sys_kinfo(void);
extern uint64 sys_setpriority(void);
extern uint64 sys_getpriority(void);
extern uint64 sys_getuid(void);
extern uint64 sys_setuid(void);

static uint64
sys_rwlktest_priv(void)
{
  if (myproc()->uid != 0)
    return -1;
  return sys_rwlktest();
}

// An array mapping syscall numbers from syscall.h
// to the function that handles the system call.
static uint64 (*syscalls[])(void) = {
  // clang-format off
  [SYS_fork]    = sys_fork,
  [SYS_exit]    = sys_exit,
  [SYS_wait]    = sys_wait,
  [SYS_pipe]    = sys_pipe,
  [SYS_read]    = sys_read,
  [SYS_kill]    = sys_kill,
  [SYS_exec]    = sys_exec,
  [SYS_fstat]   = sys_fstat,
  [SYS_chdir]   = sys_chdir,
  [SYS_dup]     = sys_dup,
  [SYS_getpid]  = sys_getpid,
  [SYS_sbrk]    = sys_sbrk,
  [SYS_pause]   = sys_pause,
  [SYS_uptime]  = sys_uptime,
  [SYS_open]    = sys_open,
  [SYS_write]   = sys_write,
  [SYS_mknod]   = sys_mknod,
  [SYS_unlink]  = sys_unlink,
  [SYS_link]    = sys_link,
  [SYS_mkdir]   = sys_mkdir,
  [SYS_close]   = sys_close,
  [SYS_sync]    = sys_sync,
  [SYS_trace]   = sys_trace,
  [SYS_interpose] = sys_interpose,
  [SYS_sigalarm]  = sys_sigalarm,
  [SYS_sigreturn] = sys_sigreturn,
  [SYS_symlink]   = sys_symlink,
  [SYS_pgpte]     = sys_pgpte,
  [SYS_vmprint]   = sys_vmprint,
  [SYS_rwlktest]  = sys_rwlktest_priv,
  [SYS_pgaccess]  = sys_pgaccess,
  [SYS_ksupernpte] = sys_ksupernpte,
  [SYS_sysinfo]   = sys_sysinfo,
  [SYS_backtrace] = sys_backtrace,
  [SYS_supercfg]  = sys_supercfg,
  [SYS_kinfo]     = sys_kinfo,
  [SYS_setpriority] = sys_setpriority,
  [SYS_getpriority] = sys_getpriority,
  [SYS_getuid]    = sys_getuid,
  [SYS_setuid]    = sys_setuid,
  // clang-format on
};

// trace 输出用的系统调用名字表。
static const char *syscall_names[] = {
  // clang-format off
  [SYS_fork]    = "fork",
  [SYS_exit]    = "exit",
  [SYS_wait]    = "wait",
  [SYS_pipe]    = "pipe",
  [SYS_read]    = "read",
  [SYS_kill]    = "kill",
  [SYS_exec]    = "exec",
  [SYS_fstat]   = "fstat",
  [SYS_chdir]   = "chdir",
  [SYS_dup]     = "dup",
  [SYS_getpid]  = "getpid",
  [SYS_sbrk]    = "sbrk",
  [SYS_pause]   = "pause",
  [SYS_uptime]  = "uptime",
  [SYS_open]    = "open",
  [SYS_write]   = "write",
  [SYS_mknod]   = "mknod",
  [SYS_unlink]  = "unlink",
  [SYS_link]    = "link",
  [SYS_mkdir]   = "mkdir",
  [SYS_close]   = "close",
  [SYS_sync]    = "sync",
  [SYS_trace]   = "trace",
  [SYS_interpose] = "interpose",
  [SYS_sigalarm]  = "sigalarm",
  [SYS_sigreturn] = "sigreturn",
  [SYS_symlink]   = "symlink",
  [SYS_pgpte]     = "pgpte",
  [SYS_vmprint]   = "vmprint",
  [SYS_rwlktest]  = "rwlktest",
  [SYS_pgaccess]  = "pgaccess",
  [SYS_ksupernpte] = "ksupernpte",
  [SYS_sysinfo]   = "sysinfo",
  [SYS_backtrace] = "backtrace",
  [SYS_supercfg]  = "supercfg",
  [SYS_kinfo]     = "kinfo",
  [SYS_setpriority] = "setpriority",
  [SYS_getpriority] = "getpriority",
  [SYS_getuid]    = "getuid",
  [SYS_setuid]    = "setuid",
  // clang-format on
};

// 沙箱：被屏蔽的系统调用默认返回 -1；open 和 exec 在路径与允许路径
// 完全一致时放行。
static int
sandbox_denied(struct proc *p, int num)
{
  char path[MAXPATH];

  if (num >= 64 || (p->sandbox_mask & (1ULL << num)) == 0)
    return 0;

  if (num != SYS_open && num != SYS_exec)
    return 1;

  if (p->sandbox_path[0] == 0)
    return 1;

  memset(path, 0, sizeof(path));
  if (fetchstr(p->trapframe->a0, path, MAXPATH) < 0)
    return 1;

  if (strncmp(path, p->sandbox_path, MAXPATH) != 0)
    return 1;

  int is_sym = 0;
  begin_op();
  struct inode *ip = namei_nofollow(path);
  if (ip != 0) {
    ilock(ip);
    is_sym = (ip->type == T_SYMLINK);
    iunlockput(ip);
  }
  end_op();
  return is_sym;
}

void
syscall(void)
{
  int num;
  struct proc *p = myproc();

  num = p->trapframe->a7;
  if (num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    // Use num to lookup the system call function for num, call it,
    // and store its return value in p->trapframe->a0
    if (sandbox_denied(p, num))
      p->trapframe->a0 = -1;
    else
      p->trapframe->a0 = syscalls[num]();

    if ((p->trace_mask >> num) & 1)
      printk("%d: syscall %s -> %ld\n", p->pid, syscall_names[num],
             p->trapframe->a0);

    if (p->kinfo) {
      uint xticks;
      read_acquire(&tickslock);
      xticks = ticks;
      read_release(&tickslock);
      p->kinfo->seq++;
      __sync_synchronize();
      p->kinfo->syscalls++;
      p->kinfo->ticks = xticks;
      p->kinfo->cpus = ncpu_online;
      __sync_synchronize();
      p->kinfo->seq++;
    }
  } else {
    printk("%d %s: unknown sys call %d\n", p->pid, p->name, num);
    p->trapframe->a0 = -1;
  }
}
