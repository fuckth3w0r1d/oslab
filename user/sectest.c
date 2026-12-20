#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/memlayout.h"
#include "kernel/riscv.h"
#include "user/user.h"

static int failures;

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
run_capture(char *prog, char *arg, char *out, int outsz, int *status_out)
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
    close(2);
    dup(fds[1]);
    close(fds[1]);
    char *argv[3];
    argv[0] = prog;
    argv[1] = arg;
    argv[2] = 0;
    exec(prog, argv);
    exit(127);
  }

  close(fds[1]);
  int off = 0;
  while (off < outsz - 1) {
    int n = read(fds[0], out + off, outsz - 1 - off);
    if (n <= 0)
      break;
    off += n;
  }
  out[off] = 0;
  close(fds[0]);

  int st = -1;
  wait(&st);
  if (status_out)
    *status_out = st;
  return off;
}

static int
parse_hex_field(const char *buf, const char *key, uint64 *val)
{
  int klen = strlen(key);
  for (const char *p = buf; *p; p++) {
    int match = 1;
    for (int i = 0; i < klen; i++) {
      if (p[i] != key[i]) {
        match = 0;
        break;
      }
    }
    if (!match)
      continue;
    p += klen;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
      p += 2;
    uint64 v = 0;
    int digits = 0;
    while (*p) {
      int d = -1;
      if (*p >= '0' && *p <= '9')
        d = *p - '0';
      else if (*p >= 'a' && *p <= 'f')
        d = *p - 'a' + 10;
      else if (*p >= 'A' && *p <= 'F')
        d = *p - 'A' + 10;
      else
        break;
      v = (v << 4) | (uint64)d;
      digits++;
      p++;
    }
    if (digits == 0)
      return -1;
    *val = v;
    return 0;
  }
  return -1;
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

static void
test_aslr(void)
{
  char b1[256], b2[256];
  uint64 t1, d1, s1, h1, t2, d2, s2, h2;
  int st1 = -1, st2 = -1;

  int fixed_ok = 0;
  if (run_capture("roppoc_vuln", "info", b1, sizeof(b1), &st1) > 0 &&
      run_capture("roppoc_vuln", "info", b2, sizeof(b2), &st2) > 0 &&
      st1 == 0 && st2 == 0 &&
      parse_hex_field(b1, "text=", &t1) == 0 &&
      parse_hex_field(b1, "stack=", &s1) == 0 &&
      parse_hex_field(b2, "text=", &t2) == 0 &&
      parse_hex_field(b2, "stack=", &s2) == 0 &&
      t1 == t2 && s1 == s2) {
    fixed_ok = 1;
  }

  int text_diff = 0, data_diff = 0, stack_diff = 0, heap_diff = 0;
  if (run_capture("roppoc_safe", "info", b1, sizeof(b1), &st1) > 0 &&
      st1 == 0 &&
      parse_hex_field(b1, "text=", &t1) == 0 &&
      parse_hex_field(b1, "data=", &d1) == 0 &&
      parse_hex_field(b1, "stack=", &s1) == 0 &&
      parse_hex_field(b1, "heap=", &h1) == 0) {
    for (int round = 0; round < 4; round++) {
      if (run_capture("roppoc_safe", "info", b2, sizeof(b2), &st2) <= 0 ||
          st2 != 0)
        break;
      if (parse_hex_field(b2, "text=", &t2) != 0 ||
          parse_hex_field(b2, "data=", &d2) != 0 ||
          parse_hex_field(b2, "stack=", &s2) != 0 ||
          parse_hex_field(b2, "heap=", &h2) != 0)
        break;
      if (t2 != t1)
        text_diff = 1;
      if (d2 != d1)
        data_diff = 1;
      if (s2 != s1)
        stack_diff = 1;
      if (h2 != h1)
        heap_diff = 1;
      if (text_diff && data_diff && stack_diff && heap_diff)
        break;
    }
  }

  check("aslr", fixed_ok && text_diff && data_diff && stack_diff && heap_diff,
        "address layout mismatch");
}

static void
test_canary(void)
{
  char out[256];
  int st = -1;

  int vuln_ok = 0;
  if (run_capture("roppoc_vuln", 0, out, sizeof(out), &st) > 0 &&
      st == 0 && contains(out, "returned without canary check")) {
    vuln_ok = 1;
  }

  int safe_ok = 0;
  if (run_capture("roppoc_safe", 0, out, sizeof(out), &st) > 0 &&
      st != 0 && contains(out, "stack smashing detected") &&
      !contains(out, "returned without canary check")) {
    safe_ok = 1;
  }

  check("canary", vuln_ok && safe_ok, "dual stack contrast failed");
}

static void
test_uid(void)
{
  if (getuid() != 0) {
    check("uid", 0, "initial uid not 0");
    return;
  }

  unlink("/tmp/rootonly");
  int rfd = open("/tmp/rootonly", O_CREATE | O_RDWR);
  if (rfd < 0) {
    check("uid", 0, "root create /tmp/rootonly failed");
    return;
  }
  write(rfd, "root", 4);
  close(rfd);

  int pid = fork();
  if (pid < 0) {
    unlink("/tmp/rootonly");
    check("uid", 0, "fork failed");
    return;
  }
  if (pid == 0) {
    int local_var = 42;
    if (setuid(100) != 0)
      exit(1);
    if (getuid() != 100)
      exit(2);
    if (setuid(0) >= 0)
      exit(3);
    if (supercfg(1) >= 0)
      exit(4);
    if (rwlktest(0) >= 0)
      exit(5);
    if (pgpte((void *)TRAPFRAME) != 0 || pgpte((void *)TRAMPOLINE) != 0)
      exit(6);
    if (pgpte(&local_var) == 0)
      exit(7);
    if (setpriority(2) != 0)
      exit(8);
    if (setpriority(0) >= 0)
      exit(9);
    if (open("/sh", O_RDWR) >= 0 || open("/ls", O_WRONLY) >= 0)
      exit(10);
    if (unlink("/echo") >= 0 || open("/badrootfile", O_CREATE | O_RDWR) >= 0)
      exit(11);
    if (mknod("/tmp/baddev", 1, 0) >= 0)
      exit(12);
    if (open("/tmp/rootonly", O_RDWR) >= 0 || unlink("/tmp/rootonly") >= 0)
      exit(13);

    int ufd = open("/tmp/u100", O_CREATE | O_RDWR);
    if (ufd < 0)
      exit(14);
    if (write(ufd, "ok", 2) != 2)
      exit(15);
    struct stat st;
    if (fstat(ufd, &st) != 0 || st.uid != 100)
      exit(16);
    close(ufd);

    ufd = open("/tmp/u100", O_RDONLY);
    char buf[4];
    if (ufd < 0 || read(ufd, buf, 2) != 2 || buf[0] != 'o' || buf[1] != 'k')
      exit(17);
    close(ufd);

    if (unlink("/tmp/u100") != 0)
      exit(18);
    exit(0);
  }

  int st = -1;
  wait(&st);
  unlink("/tmp/rootonly");

  check("uid", st == 0, "unprivileged checks failed");
}

int
main(void)
{
  test_aslr();
  test_canary();
  test_uid();

  if (failures) {
    printf("sectest: %d FAILED\n", failures);
    exit(1);
  }
  printf("sectest: ALL PASSED\n");
  exit(0);
}
