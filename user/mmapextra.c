#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"

#define MAP_FAILED ((void *)-1)

static char buf[3 * PGSIZE];

static void
fail(char *why)
{
  printf("mmapextra failure: %s, pid=%d\n", why, getpid());
  exit(1);
}

// 每页分别填充 A、B、C……
static void
make_pages(char *name, int npages)
{
  char block[1024];
  int fd;

  unlink(name);
  if ((fd = open(name, O_WRONLY | O_CREATE)) < 0)
    fail("open create");
  for (int p = 0; p < npages; p++) {
    memset(block, 'A' + p, sizeof(block));
    for (int off = 0; off < PGSIZE; off += sizeof(block))
      if (write(fd, block, sizeof(block)) != sizeof(block))
        fail("write make_pages");
  }
  if (close(fd) < 0)
    fail("close make_pages");
}

static void
make_data(char *name, char *data, int n)
{
  int fd;

  unlink(name);
  if ((fd = open(name, O_WRONLY | O_CREATE)) < 0)
    fail("open create data");
  if (write(fd, data, n) != n)
    fail("write data");
  if (close(fd) < 0)
    fail("close data");
}

static void
check_file_byte(char *name, int off, char want, char *why)
{
  int fd;

  if ((fd = open(name, O_RDONLY)) < 0)
    fail("open check");
  if (read(fd, buf, PGSIZE) < off + 1)
    fail("read check");
  if (buf[off] != want)
    fail(why);
  close(fd);
}

// 子进程写入 MAP_SHARED 页，父进程应立刻看到；退出时还要写回文件。
static void
fork_shared_test(void)
{
  int fd, pid, st;
  char *p;

  printf("mmapextra: fork shared mapping\n");
  make_pages("mmap.shared", 1);
  if ((fd = open("mmap.shared", O_RDWR)) < 0)
    fail("open shared");
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED)
    fail("mmap shared");
  close(fd);
  if (*p != 'A')
    fail("shared initial");

  if ((pid = fork()) < 0)
    fail("fork shared");
  if (pid == 0) {
    p[0] = 'S';
    p[PGSIZE - 1] = 'T';
    exit(0);
  }
  st = -1;
  wait(&st);
  if (st != 0)
    fail("shared child");
  if (p[0] != 'S' || p[PGSIZE - 1] != 'T')
    fail("shared page not shared after fork");
  if (munmap(p, PGSIZE) < 0)
    fail("munmap shared");

  if ((fd = open("mmap.shared", O_RDONLY)) < 0)
    fail("open shared read");
  if (read(fd, buf, PGSIZE) != PGSIZE)
    fail("read shared");
  if (buf[0] != 'S' || buf[PGSIZE - 1] != 'T')
    fail("shared fork writeback");
  close(fd);
  unlink("mmap.shared");
  printf("mmapextra: fork shared mapping: OK\n");
}

// 子进程不调用 munmap，直接 exit；退出清理必须把共享脏页写回。
static void
exit_writeback_test(void)
{
  int fd, pid, st;
  char *p;

  printf("mmapextra: exit writeback\n");
  make_pages("mmap.exit", 1);
  if ((pid = fork()) < 0)
    fail("fork exit");
  if (pid == 0) {
    if ((fd = open("mmap.exit", O_RDWR)) < 0)
      fail("open exit");
    p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED)
      fail("mmap exit");
    close(fd);
    if (*p != 'A')
      fail("exit initial");
    p[0] = 'E';
    p[PGSIZE - 1] = 'X';
    exit(0); // 不 munmap，验证进程退出时的自动清理
  }
  st = -1;
  wait(&st);
  if (st != 0)
    fail("exit child");
  if ((fd = open("mmap.exit", O_RDONLY)) < 0)
    fail("open exit read");
  if (read(fd, buf, PGSIZE) != PGSIZE)
    fail("read exit");
  if (buf[0] != 'E' || buf[PGSIZE - 1] != 'X')
    fail("exit writeback");
  close(fd);
  unlink("mmap.exit");
  printf("mmapextra: exit writeback: OK\n");
}

// MAP_PRIVATE 自己的写入以及 fork 后子进程的写入都不能回到文件。
static void
private_cow_test(void)
{
  int fd, pid, st;
  char *p;

  printf("mmapextra: private COW\n");
  make_pages("mmap.priv", 1);
  if ((fd = open("mmap.priv", O_RDWR)) < 0)
    fail("open priv");
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  if (p == MAP_FAILED)
    fail("mmap priv");
  close(fd);
  if (*p != 'A')
    fail("priv initial");
  p[0] = 'P'; // 第一次写入触发私有映射的 COW

  if ((pid = fork()) < 0)
    fail("fork priv");
  if (pid == 0) {
    if (p[0] != 'P')
      fail("priv child inherited");
    p[0] = 'C';
    if (p[0] != 'C')
      fail("priv child write");
    exit(0);
  }
  st = -1;
  wait(&st);
  if (st != 0)
    fail("priv child status");
  if (p[0] != 'P')
    fail("private page changed by child");
  if (munmap(p, PGSIZE) < 0)
    fail("munmap priv");

  if ((fd = open("mmap.priv", O_RDONLY)) < 0)
    fail("open priv read");
  if (read(fd, buf, PGSIZE) != PGSIZE)
    fail("read priv");
  if (buf[0] != 'A')
    fail("private write reached file");
  close(fd);
  unlink("mmap.priv");
  printf("mmapextra: private COW: OK\n");
}

// offset 参数定位第二页，并验证第二页的修改写回正确位置。
static void
offset_test(void)
{
  int fd;
  char *p;

  printf("mmapextra: mmap offset\n");
  make_pages("mmap.offset", 2);
  if ((fd = open("mmap.offset", O_RDWR)) < 0)
    fail("open offset");
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, PGSIZE);
  if (p == MAP_FAILED)
    fail("mmap offset");
  close(fd);
  if (p[0] != 'B' || p[PGSIZE - 1] != 'B')
    fail("offset content");
  p[0] = 'Z';
  if (munmap(p, PGSIZE) < 0)
    fail("munmap offset");

  if ((fd = open("mmap.offset", O_RDONLY)) < 0)
    fail("open offset read");
  if (read(fd, buf, PGSIZE) != PGSIZE)
    fail("read offset page 0");
  if (buf[0] != 'A' || buf[PGSIZE - 1] != 'A')
    fail("offset modified page 0");
  if (read(fd, buf, PGSIZE) != PGSIZE)
    fail("read offset page 1");
  if (buf[0] != 'Z' || buf[1] != 'B' || buf[PGSIZE - 1] != 'B')
    fail("offset writeback");
  close(fd);
  unlink("mmap.offset");
  printf("mmapextra: mmap offset: OK\n");
}

// 通过 read/write 系统调用访问尚未装入的映射页，验证 copyout/copyin
// 会触发按需调页，copyout 还会把页标脏并最终写回。
static void
kernel_io_test(void)
{
  int fd;
  char *p, *q;

  printf("mmapextra: kernel copyin/copyout\n");
  make_pages("mmap.dst", 1);
  make_data("mmap.src", "hello", 5);
  if ((fd = open("mmap.dst", O_RDWR)) < 0)
    fail("open dst");
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED)
    fail("mmap dst");
  close(fd);

  // p 还没有被访问过，read 的 copyout 必须按需装入 dst 页并写入 "hello"。
  if ((fd = open("mmap.src", O_RDONLY)) < 0)
    fail("open src");
  if (read(fd, p, 5) != 5)
    fail("read into lazy mapping");
  close(fd);
  if (memcmp(p, "hello", 5) != 0)
    fail("copyout content");
  if (munmap(p, PGSIZE) < 0)
    fail("munmap dst");
  check_file_byte("mmap.dst", 0, 'h', "copyout did not dirty page");
  if ((fd = open("mmap.dst", O_RDONLY)) < 0)
    fail("open dst read");
  if (read(fd, buf, 5) != 5)
    fail("read dst");
  if (memcmp(buf, "hello", 5) != 0)
    fail("copyout writeback");
  close(fd);

  // write 的 copyin 从一张尚未装入的只读映射中读取内容。
  if ((fd = open("mmap.src", O_RDONLY)) < 0)
    fail("open src copyin");
  q = mmap(0, PGSIZE, PROT_READ, MAP_SHARED, fd, 0);
  if (q == MAP_FAILED)
    fail("mmap src");
  close(fd);
  unlink("mmap.sink");
  if ((fd = open("mmap.sink", O_WRONLY | O_CREATE)) < 0)
    fail("open sink");
  if (write(fd, q, 5) != 5)
    fail("write from lazy mapping");
  close(fd);
  check_file_byte("mmap.sink", 0, 'h', "copyin content");
  if (munmap(q, PGSIZE) < 0)
    fail("munmap src");
  unlink("mmap.dst");
  unlink("mmap.src");
  unlink("mmap.sink");
  printf("mmapextra: kernel copyin/copyout: OK\n");
}

// read(fd, 映射地址, n) 中映射与 fd 指向同一个 inode，验证缺页代码
// 不会重复获取调用者已经持有的 inode 锁。
static void
self_file_test(void)
{
  int fd;
  char *p;

  printf("mmapextra: read into mapping of same inode\n");
  make_data("mmap.self", "hello", 5);
  if ((fd = open("mmap.self", O_RDWR)) < 0)
    fail("open self");
  p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED)
    fail("mmap self");
  close(fd);
  if ((fd = open("mmap.self", O_RDONLY)) < 0)
    fail("open self read");
  if (read(fd, p, 5) != 5)
    fail("read self");
  close(fd);
  if (memcmp(p, "hello", 5) != 0)
    fail("self content");
  if (munmap(p, PGSIZE) < 0)
    fail("munmap self");
  unlink("mmap.self");
  printf("mmapextra: read into mapping of same inode: OK\n");
}

// munmap 中间一页会拆成两个 VMA；两侧页仍可访问，中间页写回文件。
static void
split_test(void)
{
  int fd;
  char *p;

  printf("mmapextra: middle munmap split\n");
  make_pages("mmap.split", 3);
  if ((fd = open("mmap.split", O_RDWR)) < 0)
    fail("open split");
  p = mmap(0, 3 * PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED)
    fail("mmap split");
  close(fd);

  p[0] = 'a';
  p[PGSIZE] = 'b';
  p[2 * PGSIZE] = 'c';
  if (munmap(p + PGSIZE, PGSIZE) < 0)
    fail("munmap middle");
  if (p[0] != 'a' || p[2 * PGSIZE] != 'c')
    fail("split remaining pages");
  if (munmap(p, PGSIZE) < 0)
    fail("munmap left");
  if (munmap(p + 2 * PGSIZE, PGSIZE) < 0)
    fail("munmap right");

  if ((fd = open("mmap.split", O_RDONLY)) < 0)
    fail("open split read");
  if (read(fd, buf, 3 * PGSIZE) != 3 * PGSIZE)
    fail("read split");
  if (buf[0] != 'a' || buf[PGSIZE] != 'b' || buf[2 * PGSIZE] != 'c')
    fail("split writeback");
  close(fd);
  unlink("mmap.split");
  printf("mmapextra: middle munmap split: OK\n");
}

static void
error_test(void)
{
  int fd;
  char *p;

  printf("mmapextra: argument validation\n");
  make_pages("mmap.err", 1);
  if ((fd = open("mmap.err", O_RDWR)) < 0)
    fail("open err");
  if (mmap(0, 0, PROT_READ, MAP_SHARED, fd, 0) != MAP_FAILED)
    fail("zero length mmap succeeded");
  if (mmap(0, PGSIZE, PROT_READ, MAP_SHARED, fd, 1) != MAP_FAILED)
    fail("unaligned offset mmap succeeded");
  if (mmap(0, PGSIZE, PROT_READ, 0, fd, 0) != MAP_FAILED)
    fail("mmap without shared/private succeeded");
  if (mmap(0, PGSIZE, 0x1000, MAP_SHARED, fd, 0) != MAP_FAILED)
    fail("mmap with unknown prot succeeded");
  p = mmap(0, PGSIZE, PROT_READ, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED)
    fail("valid mmap failed");
  if (munmap((char *)p + 1, PGSIZE) != -1)
    fail("unaligned munmap succeeded");
  if (munmap(p, PGSIZE) != 0)
    fail("valid munmap failed");
  close(fd);
  unlink("mmap.err");
  printf("mmapextra: argument validation: OK\n");
}

int
main(void)
{
  fork_shared_test();
  exit_writeback_test();
  private_cow_test();
  offset_test();
  kernel_io_test();
  self_file_test();
  split_test();
  error_test();
  printf("mmapextra: all tests succeeded\n");
  exit(0);
}
