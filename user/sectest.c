#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/elf.h"
#include "kernel/memlayout.h"
#include "kernel/riscv.h"
#include "user/user.h"

struct probe_info {
  uint64 text;
  uint64 data;
  uint64 stack;
  uint64 heap;
  uint64 guard;
};

static uint64 global_data = 0x55aa33cc11ee7799ULL;
static int failures;

int main(int argc, char *argv[]);

static void
check(const char *tag, int cond, const char *msg)
{
  if (cond) {
    printf("sectest: %s OK\n", tag);
  } else {
    printf("sectest: %s FAIL (%s)\n", tag, msg);
    failures++;
  }
}

static int
contains(const char *hay, const char *needle)
{
  int nlen = strlen(needle);
  if (nlen == 0)
    return 1;
  for (const char *p = hay; *p; p++) {
    int i = 0;
    while (i < nlen && p[i] == needle[i])
      i++;
    if (i == nlen)
      return 1;
  }
  return 0;
}

static int
read_exact(int fd, void *buf, int n)
{
  char *p = (char *)buf;
  int off = 0;
  while (off < n) {
    int r = read(fd, p + off, n - off);
    if (r <= 0)
      return -1;
    off += r;
  }
  return 0;
}

static int
self_probe(struct probe_info *out)
{
  int fds[2];
  if (pipe(fds) < 0)
    return -1;

  int pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return -1;
  }
  if (pid == 0) {
    close(fds[0]);
    close(1);
    dup(fds[1]);
    close(fds[1]);
    char *argv[] = {"sectest", "--probe", 0};
    exec("sectest", argv);
    exit(127);
  }

  close(fds[1]);
  int ok = (read_exact(fds[0], out, sizeof(*out)) == 0);
  close(fds[0]);

  int st = -1;
  wait(&st);
  return (ok && st == 0) ? 0 : -1;
}

static void __attribute__((noinline, used))
unreachable_target(void)
{
  exit(42);
}

static void __attribute__((noinline))
fill_stack_words(volatile uint64 *dst, int ra_index, uint64 ret_addr)
{
  for (int i = 0; i < ra_index; i++)
    dst[i] = 0x4141414141414141ULL;
  dst[ra_index] = ret_addr;
}

static int __attribute__((noinline))
trigger_stack_smash(void)
{
  volatile uint64 buf[4];
  uint64 ra_addr = (uint64)__builtin_frame_address(0) - 8;
  int ra_index = (int)((ra_addr - (uint64)buf) / sizeof(uint64));
  fill_stack_words(buf, ra_index, (uint64)unreachable_target);
  return (int)buf[0];
}

static int __attribute__((noinline))
normal_stack_use(void)
{
  volatile char buf[32];
  for (int i = 0; i < 32; i++)
    buf[i] = (char)(i + 1);
  return (int)buf[0] + (int)buf[31];
}

static int
write_synthetic_elf(const char *path, uint32 flags, uint64 entry)
{
  struct elfhdr elf;
  struct proghdr ph;

  memset(&elf, 0, sizeof(elf));
  elf.magic = ELF_MAGIC;
  elf.type = ELF_ET_EXEC;
  elf.phoff = sizeof(elf);
  elf.phentsize = sizeof(ph);
  elf.phnum = 1;
  elf.entry = entry;

  memset(&ph, 0, sizeof(ph));
  ph.type = ELF_PROG_LOAD;
  ph.flags = flags;
  ph.off = 0;
  ph.vaddr = 0;
  ph.filesz = sizeof(elf);
  ph.memsz = sizeof(elf);
  ph.align = PGSIZE;

  unlink(path);
  int fd = open(path, O_CREATE | O_RDWR);
  if (fd < 0)
    return -1;
  int ok = (write(fd, &elf, sizeof(elf)) == sizeof(elf) &&
            write(fd, &ph, sizeof(ph)) == sizeof(ph));
  close(fd);
  if (!ok) {
    unlink(path);
    return -1;
  }
  return 0;
}

static int
exec_fails(const char *path)
{
  int pid = fork();
  if (pid < 0)
    return 0;
  if (pid == 0) {
    char *argv[] = {(char *)path, 0};
    exec((char *)path, argv);
    exit(77);
  }
  int st = -1;
  wait(&st);
  return st == 77;
}

static int
child_killed(void (*fn)(void))
{
  int pid = fork();
  if (pid < 0)
    return 0;
  if (pid == 0) {
    fn();
    exit(0);
  }
  int st = 0;
  wait(&st);
  return st != 0;
}

static void
touch_null_page(void)
{
  volatile char *p = (volatile char *)0;
  char v = *p;
  if (v == 123)
    exit(1);
}

static void
touch_null_after_fork(void)
{
  int pid = fork();
  if (pid < 0)
    exit(0);
  if (pid == 0) {
    touch_null_page();
    exit(0);
  }
  int st = 0;
  wait(&st);
  exit(st == 0 ? 0 : 1);
}

static void
write_text_page(void)
{
  volatile char *p = (volatile char *)main;
  *p = 0;
}

static void
test_canary(void)
{
  struct usyscall *u = (struct usyscall *)USYSCALL;
  uint64 g0 = u->stack_guard;
  if (g0 == 0 || (g0 & 0xffULL) != 0) {
    check("canary-guard", 0, "invalid guard or non-zero low byte");
    return;
  }

  pte_t upte = (pte_t)pgpte((void *)USYSCALL);
  if ((upte & (PTE_V | PTE_R | PTE_U)) != (PTE_V | PTE_R | PTE_U) ||
      (upte & (PTE_W | PTE_X)) != 0) {
    check("canary-guard", 0, "USYSCALL page permissions wrong");
    return;
  }

  struct probe_info p1, p2;
  if (self_probe(&p1) < 0 || self_probe(&p2) < 0 ||
      p1.guard == 0 || p2.guard == 0 ||
      (p1.guard & 0xffULL) != 0 || (p2.guard & 0xffULL) != 0 ||
      p1.guard == p2.guard) {
    check("canary-guard", 0, "guard not randomized across exec");
    return;
  }

  if (normal_stack_use() != 33) {
    check("canary-guard", 0, "normal stack use failed");
    return;
  }
  check("canary-guard", 1, "");

  int fds[2];
  if (pipe(fds) < 0) {
    check("canary-detect", 0, "pipe failed");
    return;
  }
  int pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    check("canary-detect", 0, "fork failed");
    return;
  }
  if (pid == 0) {
    close(fds[0]);
    close(2);
    dup(fds[1]);
    close(fds[1]);
    trigger_stack_smash();
    exit(0);
  }
  close(fds[1]);
  char errbuf[128];
  int off = 0;
  while (off < (int)sizeof(errbuf) - 1) {
    int n = read(fds[0], errbuf + off, sizeof(errbuf) - 1 - off);
    if (n <= 0)
      break;
    off += n;
  }
  errbuf[off] = 0;
  close(fds[0]);

  int st = 0;
  wait(&st);
  check("canary-detect",
        st != 0 && st != 42 && contains(errbuf, "stack smashing detected"),
        "stack smash not caught");
}

static void
test_aslr_wx(void)
{
  struct probe_info p[4];
  for (int i = 0; i < 4; i++) {
    if (self_probe(&p[i]) < 0) {
      check("aslr", 0, "self probe failed");
      return;
    }
    if (p[i].text < PGSIZE || p[i].data <= p[i].text ||
        p[i].stack <= p[i].data || p[i].heap <= p[i].stack) {
      check("aslr", 0, "unexpected segment ordering");
      return;
    }
  }

  int text_diff = 0, data_diff = 0, stack_rel_diff = 0, heap_rel_diff = 0;
  int data_offset_ok = 1;
  uint64 d0 = p[0].data - p[0].text;
  uint64 s0 = p[0].stack - p[0].text;
  uint64 h0 = p[0].heap - p[0].stack;

  for (int i = 1; i < 4; i++) {
    if (p[i].text != p[0].text)
      text_diff = 1;
    if (p[i].data != p[0].data)
      data_diff = 1;
    if (p[i].data - p[i].text != d0)
      data_offset_ok = 0;
    if (p[i].stack - p[i].text != s0)
      stack_rel_diff = 1;
    if (p[i].heap - p[i].stack != h0)
      heap_rel_diff = 1;
  }

  check("aslr",
        text_diff && data_diff && data_offset_ok &&
        stack_rel_diff && heap_rel_diff,
        "segments not independently randomized");

  int local_var = 7;
  char *heap_buf = malloc(PGSIZE);
  if (heap_buf == 0) {
    check("wx-pte", 0, "malloc failed");
    return;
  }
  heap_buf[0] = 1;

  pte_t tpte = (pte_t)pgpte((void *)PGROUNDDOWN((uint64)main));
  pte_t dpte = (pte_t)pgpte((void *)PGROUNDDOWN((uint64)&global_data));
  pte_t spte = (pte_t)pgpte((void *)PGROUNDDOWN((uint64)&local_var));
  pte_t hpte = (pte_t)pgpte((void *)PGROUNDDOWN((uint64)heap_buf));
  free(heap_buf);

  int pte_ok =
      ((tpte & (PTE_V | PTE_U | PTE_R | PTE_X)) == (PTE_V | PTE_U | PTE_R | PTE_X)) &&
      ((tpte & PTE_W) == 0) &&
      ((dpte & (PTE_V | PTE_U | PTE_R | PTE_W)) == (PTE_V | PTE_U | PTE_R | PTE_W)) &&
      ((dpte & PTE_X) == 0) &&
      ((spte & (PTE_V | PTE_U | PTE_R | PTE_W)) == (PTE_V | PTE_U | PTE_R | PTE_W)) &&
      ((spte & PTE_X) == 0) &&
      ((hpte & (PTE_V | PTE_U | PTE_R | PTE_W)) == (PTE_V | PTE_U | PTE_R | PTE_W)) &&
      ((hpte & PTE_X) == 0);
  check("wx-pte", pte_ok, "page table violates W^X");

  int rwx_ok = 0, badent_ok = 0;
  if (write_synthetic_elf("/tmp/sec_rwx.elf",
                          ELF_PROG_FLAG_READ | ELF_PROG_FLAG_WRITE |
                              ELF_PROG_FLAG_EXEC,
                          0) == 0) {
    rwx_ok = exec_fails("/tmp/sec_rwx.elf");
    unlink("/tmp/sec_rwx.elf");
  }
  if (write_synthetic_elf("/tmp/sec_badent.elf",
                          ELF_PROG_FLAG_READ | ELF_PROG_FLAG_WRITE, 0) == 0) {
    badent_ok = exec_fails("/tmp/sec_badent.elf");
    unlink("/tmp/sec_badent.elf");
  }
  check("wx-exec", rwx_ok && badent_ok, "loader accepted RWX or non-X entry ELF");

  int low_unmapped = (pgpte((void *)0) == 0);
  int null_fault = child_killed(touch_null_page);
  int fork_null_fault = child_killed(touch_null_after_fork);
  int text_ro_fault = child_killed(write_text_page);
  check("va-guard",
        low_unmapped && null_fault && fork_null_fault && text_ro_fault,
        "low gap or text write protection failed");
}

static void
test_uid(void)
{
  if (getuid() != 0 || setuid(-1) >= 0 || setuid(256) >= 0 || getuid() != 0) {
    check("uid-bounds", 0, "root uid or bounds check failed");
    return;
  }
  if (pgpte((void *)TRAPFRAME) == 0) {
    check("uid-bounds", 0, "root pgpte TRAPFRAME failed");
    return;
  }
  int old_super = supercfg(0);
  if (old_super < 0) {
    check("uid-bounds", 0, "root supercfg failed");
    return;
  }
  supercfg(old_super);
  check("uid-bounds", 1, "");

  unlink("/tmp/sec_root");
  unlink("/tmp/sec_u100");
  unlink("/tmp/sec_u101");
  unlink("/tmp/sec_d100/f");
  unlink("/tmp/sec_d100");

  int rfd = open("/tmp/sec_root", O_CREATE | O_RDWR);
  if (rfd < 0 || write(rfd, "root", 4) != 4) {
    if (rfd >= 0)
      close(rfd);
    check("uid-priv", 0, "root setup failed");
    return;
  }
  close(rfd);

  int pid = fork();
  if (pid < 0) {
    unlink("/tmp/sec_root");
    check("uid-priv", 0, "fork failed");
    return;
  }
  if (pid == 0) {
    int local_var = 9;
    setpriority(1);
    if (setuid(100) != 0)
      exit(1);
    if (getuid() != 100)
      exit(2);
    if (setuid(0) >= 0 || setuid(101) >= 0 || setuid(100) >= 0)
      exit(3);
    if (getuid() != 100)
      exit(4);

    int gpid = fork();
    if (gpid < 0)
      exit(5);
    if (gpid == 0) {
      if (getuid() != 100 || setuid(0) >= 0)
        exit(1);
      exit(0);
    }
    int gst = -1;
    wait(&gst);
    if (gst != 0)
      exit(6);

    int epid = fork();
    if (epid < 0)
      exit(7);
    if (epid == 0) {
      char *argv[] = {"sectest", "--uid-check", 0};
      exec("sectest", argv);
      exit(127);
    }
    int est = -1;
    wait(&est);
    if (est != 100)
      exit(8);

    if (supercfg(1) >= 0 || supercfg(0) >= 0)
      exit(9);
    if (rwlktest(0) >= 0)
      exit(10);
    if (pgpte((void *)KINFO) != 0 || pgpte((void *)USYSCALL) != 0 ||
        pgpte((void *)TRAPFRAME) != 0 || pgpte((void *)TRAMPOLINE) != 0)
      exit(11);
    if (pgpte(&local_var) == 0)
      exit(12);
    if (setpriority(2) != 0)
      exit(13);
    if (setpriority(1) >= 0 || setpriority(0) >= 0)
      exit(14);
    if (mknod("/tmp/sec_dev", 1, 0) >= 0)
      exit(15);

    if (open("/sh", O_RDWR) >= 0 || open("/ls", O_WRONLY) >= 0 ||
        open("/cat", O_RDONLY | O_TRUNC) >= 0 || unlink("/echo") >= 0)
      exit(16);
    if (open("/sec_badroot", O_CREATE | O_RDWR) >= 0 || mkdir("/sec_baddir") >= 0)
      exit(17);
    if (link("/sh", "/tmp/sec_hl") >= 0)
      exit(18);
    int ronly = open("/README", O_RDONLY);
    if (ronly < 0)
      exit(19);
    close(ronly);

    if (open("/tmp/sec_root", O_RDWR) >= 0 ||
        open("/tmp/sec_root", O_RDONLY | O_TRUNC) >= 0 ||
        unlink("/tmp/sec_root") >= 0)
      exit(20);

    int ufd = open("/tmp/sec_u100", O_CREATE | O_RDWR);
    if (ufd < 0 || write(ufd, "u100", 4) != 4)
      exit(21);
    struct stat st;
    if (fstat(ufd, &st) != 0 || st.uid != 100)
      exit(22);
    close(ufd);

    ufd = open("/tmp/sec_u100", O_RDONLY);
    char buf[8];
    if (ufd < 0 || read(ufd, buf, 4) != 4 ||
        memcmp(buf, "u100", 4) != 0)
      exit(23);
    close(ufd);

    if (mkdir("/tmp/sec_d100") != 0)
      exit(24);
    int dfd = open("/tmp/sec_d100/f", O_CREATE | O_RDWR);
    if (dfd < 0 || write(dfd, "x", 1) != 1)
      exit(25);
    close(dfd);
    exit(0);
  }

  int st1 = -1;
  wait(&st1);
  check("uid-priv", st1 == 0, "unprivileged syscall or fs check failed");

  int pid2 = fork();
  if (pid2 < 0) {
    check("uid-cross", 0, "fork uid 101 failed");
  } else if (pid2 == 0) {
    if (setuid(101) != 0)
      exit(1);
    if (open("/tmp/sec_u100", O_RDWR) >= 0 ||
        open("/tmp/sec_u100", O_RDONLY | O_TRUNC) >= 0 ||
        unlink("/tmp/sec_u100") >= 0)
      exit(2);
    if (open("/tmp/sec_d100/other", O_CREATE | O_RDWR) >= 0 ||
        unlink("/tmp/sec_d100/f") >= 0)
      exit(3);
    int rd = open("/tmp/sec_u100", O_RDONLY);
    if (rd < 0)
      exit(4);
    close(rd);

    int u2 = open("/tmp/sec_u101", O_CREATE | O_RDWR);
    struct stat st;
    if (u2 < 0 || write(u2, "ok", 2) != 2 ||
        fstat(u2, &st) != 0 || st.uid != 101)
      exit(5);
    close(u2);
    if (unlink("/tmp/sec_u101") != 0)
      exit(6);
    exit(0);
  } else {
    int st2 = -1;
    wait(&st2);

    int pid3 = fork();
    int st3 = -1;
    if (pid3 == 0) {
      if (setuid(100) != 0)
        exit(1);
      if (unlink("/tmp/sec_u100") != 0 ||
          unlink("/tmp/sec_d100/f") != 0 ||
          unlink("/tmp/sec_d100") != 0)
        exit(2);
      exit(0);
    }
    if (pid3 > 0)
      wait(&st3);
    check("uid-cross", st2 == 0 && st3 == 0, "cross-uid /tmp isolation failed");
  }

  unlink("/tmp/sec_u100");
  unlink("/tmp/sec_d100/f");
  unlink("/tmp/sec_d100");
  unlink("/tmp/sec_root");
}

int
main(int argc, char *argv[])
{
  if (argc == 2 && strcmp(argv[1], "--probe") == 0) {
    int stack_var = 1;
    uint64 heap_base = (uint64)sbrk(0);
    struct usyscall *u = (struct usyscall *)USYSCALL;
    struct probe_info info;
    info.text = (uint64)main;
    info.data = (uint64)&global_data;
    info.stack = (uint64)&stack_var;
    info.heap = heap_base;
    info.guard = u->stack_guard;
    write(1, &info, sizeof(info));
    exit(0);
  }
  if (argc == 2 && strcmp(argv[1], "--uid-check") == 0) {
    exit(getuid());
  }

  test_canary();
  test_aslr_wx();
  test_uid();

  if (failures) {
    printf("sectest: %d FAILED\n", failures);
    exit(1);
  }
  printf("sectest: ALL PASSED\n");
  exit(0);
}
