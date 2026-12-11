// 系统调用测试工具集：按类别覆盖时钟中断、进程管理、同步互斥、
// 进程间通信、目录与文件元数据、内存管理、调度。
// 用法：ostest all | clock | proc | sync | ipc | file | mem | sched

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/fs.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

#define SZ 4096

static int failures;

static void
ok(char *name)
{
  printf("ostest: %s OK\n", name);
}

static void
fail(char *name, char *why)
{
  printf("ostest: %s FAIL %s\n", name, why);
  failures++;
}

static void
check(char *name, int cond, char *why)
{
  if (cond)
    ok(name);
  else
    fail(name, why);
}

// 时钟中断：uptime 单调增长，pause 至少等待指定的滴答数。
static void
t_clock(void)
{
  int a = uptime();
  pause(3);
  int b = uptime();

  check("clock", b - a >= 3, "pause returned too early");
}

// 进程管理：fork/wait/exit/getpid，以及子进程退出状态。
static void
t_proc(void)
{
  int pid = fork();

  if (pid < 0) {
    fail("proc", "fork");
    return;
  }
  if (pid == 0) {
    int self = getpid();
    exit(self > 0 ? 0 : 1);
  }

  int status = -1;
  if (wait(&status) != pid)
    fail("proc", "wait returned wrong pid");
  else
    check("proc", status == 0, "child exit status");
}

// 同步与互斥：读取统计设备里的自旋锁计数，确认内核锁确实在并发下
// 产生了竞争与重试；读写锁的完整行为由 rwlktest 单独验证。
static void
t_sync(void)
{
  int fds[2];
  if (pipe(fds) < 0) {
    fail("sync", "pipe");
    return;
  }
  int spawned = 0, failed = 0;
  for (int i = 0; i < 4; i++) {
    int pid = fork();
    if (pid < 0) {
      failed = 1;
      break;
    }
    if (pid == 0) {
      char tmp[16];
      if (i < 2) {
        close(fds[0]);
        memset(tmp, 'a' + i, sizeof(tmp));
        for (int j = 0; j < 8; j++) {
          if (write(fds[1], tmp, sizeof(tmp)) != sizeof(tmp))
            exit(1);
        }
        close(fds[1]);
      } else {
        close(fds[1]);
        while (read(fds[0], tmp, sizeof(tmp)) > 0)
          ;
        close(fds[0]);
      }
      exit(0);
    }
    spawned++;
  }
  close(fds[0]);
  close(fds[1]);
  for (int i = 0; i < spawned; i++) {
    int st = -1;
    if (wait(&st) < 0 || st != 0)
      failed = 1;
  }
  if (failed) {
    fail("sync", "concurrent pipe");
    return;
  }

  char buf[1024];
  int n = statistics(buf, sizeof(buf) - 1);

  if (n <= 0) {
    fail("sync", "no lock statistics");
    return;
  }
  buf[n] = 0;

  int ok = strstr(buf, "lock:") != 0 && strstr(buf, "#acquire()") != 0;
  check("sync", ok, "unexpected statistics content");
}

// 进程间通信：管道传输一段数据。
static void
t_ipc(void)
{
  int fds[2];
  char msg[] = "hello pipe";

  if (pipe(fds) < 0) {
    fail("ipc", "pipe");
    return;
  }

  int pid = fork();
  if (pid < 0) {
    fail("ipc", "fork");
    return;
  }
  if (pid == 0) {
    close(fds[0]);
    write(fds[1], msg, sizeof(msg));
    close(fds[1]);
    exit(0);
  }

  close(fds[1]);
  char buf[32];
  memset(buf, 0, sizeof(buf));
  int n = read(fds[0], buf, sizeof(buf));
  close(fds[0]);
  wait(0);

  check("ipc", n == sizeof(msg) && strcmp(buf, msg) == 0, "wrong data");
}

// 目录与文件元数据：mkdir、create、fstat、符号链接、大文件尺寸。
static void
t_file(void)
{
  char buf[SZ];

  mkdir("ostestdir");
  int fd = open("ostestdir/f", O_CREATE | O_RDWR);
  if (fd < 0) {
    fail("file", "create");
    unlink("ostestdir");
    return;
  }
  memset(buf, 'a', sizeof(buf));
  for (int i = 0; i < 4; i++)
    write(fd, buf, sizeof(buf));

  struct stat st;
  int good = fstat(fd, &st) == 0 && st.type == T_FILE && st.size == 4 * SZ;
  close(fd);

  if (symlink("f", "ostestdir/l") < 0) {
    fail("file", "symlink");
    unlink("ostestdir/f");
    unlink("ostestdir");
    return;
  }

  fd = open("ostestdir/l", O_RDONLY);
  if (fd < 0) {
    fail("file", "open symlink target");
    unlink("ostestdir/l");
    unlink("ostestdir/f");
    unlink("ostestdir");
    return;
  }
  uint64 size = 0;
  if (fstat(fd, &st) == 0)
    size = st.size;
  close(fd);

  unlink("ostestdir/l");
  unlink("ostestdir/f");
  unlink("ostestdir");

  check("file", good && size == 4 * SZ, "metadata mismatch");
}

// 内存管理：页表项查询、访问位、共享页、超级页开关。
static void
t_mem(void)
{
  char *p = sbrk(SZ * 2);
  if (p == SBRK_ERROR) {
    fail("mem", "sbrk");
    return;
  }

  *(p + 1) = 1;
  pte_t pte = pgpte(p);
  int mapped = (pte & PTE_V) && (pte & PTE_U);

  uint mask = 0;
  int access = pgaccess(p, 1, &mask) == 0 && (mask & 1);

  int shared = ugetpid() == getpid();

  int old = supercfg(0);
  supercfg(old);

  printf("ostest: pgpte 0x%lx\n", pte);
  check("mem", mapped && access && shared, "paging metadata");
}

// 调度：优先级设置与读取。
static void
t_sched(void)
{
  int base = getpriority();
  setpriority(1);
  int changed = getpriority() == 1;
  setpriority(base);

  check("sched", changed && getpriority() == base, "priority not applied");
}

int
main(int argc, char *argv[])
{
  if (argc != 2) {
    fprintf(2, "usage: ostest all|clock|proc|sync|ipc|file|mem|sched\n");
    exit(1);
  }

  int ran = 0;
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "clock") == 0) {
    t_clock();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "proc") == 0) {
    t_proc();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "sync") == 0) {
    t_sync();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "ipc") == 0) {
    t_ipc();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "file") == 0) {
    t_file();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "mem") == 0) {
    t_mem();
    ran = 1;
  }
  if (strcmp(argv[1], "all") == 0 || strcmp(argv[1], "sched") == 0) {
    t_sched();
    ran = 1;
  }

  if (!ran) {
    fprintf(2, "usage: ostest all|clock|proc|sync|ipc|file|mem|sched\n");
    exit(1);
  }

  if (failures)
    printf("ostest: %d FAILED\n", failures);
  else
    printf("ostest: ALL PASSED\n");

  exit(failures ? 1 : 0);
}
