#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

// 内核数据结构查询工具：
//   1. sysinfo 系统调用把内核统计复制到用户缓冲区；
//   2. kinfo 通过只读共享页读取同一份数据，不需要进入内核；
//   3. trace 打开系统调用跟踪，观察下面的调用过程。

int
main(void)
{
  struct sysinfo a;
  struct kinfo b;

  if (sysinfo(&a) < 0) {
    printf("sysinfotest: sysinfo failed\n");
    exit(1);
  }

  printf("sysinfotest: freemem %ld bytes, nproc %ld, superpages %ld, ticks %ld\n",
         a.freemem, a.nproc, a.nsuperfree, a.ticks);

  trace(1 << 1 | 1 << 11);
  getpid();
  trace(0);

  struct kinfo *k = (struct kinfo *)KINFO;
  printf("sysinfotest: shared page ticks %ld syscalls %ld cpus %ld\n",
         k->ticks, k->syscalls, k->cpus);

  if (kinfo(&b) < 0) {
    printf("sysinfotest: kinfo failed\n");
    exit(1);
  }

  if (b.nproc < 1 || b.cpus < 1 || b.freemem == 0) {
    printf("sysinfotest: unexpected values\n");
    exit(1);
  }

  printf("sysinfotest: OK\n");
  exit(0);
}
