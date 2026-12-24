#include "kernel/types.h"
#include "user/user.h"

#define CHECK(expr) do { if (!(expr)) { \
  fprintf(2,"netverify failed at line %d\n",__LINE__); exit(1); } } while (0)

static uint src;
static ushort sport;
static char buf[512];

static void
one(int port, int n, int cap, int value)
{
  CHECK(recv(port, &src, &sport, buf, cap) == n);
  CHECK(src == 0x0a000202 && sport == 12345);
  for (int j = 0; j < n; j++)
    CHECK((uchar)buf[j] == (uchar)(value + j));
}

static void
reader(int port)
{
  for (int i = 0; i < 100; i++) {
    one(port, 2, 2, port + i);
    CHECK(send(port, src, sport, buf, 2) == 0);
  }
}

int
main(void)
{
  CHECK(recv(2000, &src, &sport, buf, 1) == -1);
  for (int i = 0; i < 64; i++) CHECK(bind(2000+i) == 0);
  CHECK(bind(3000) == -1 && bind(2000) == 0);
  for (int i = 2; i < 64; i++) CHECK(unbind(2000+i) == 0);
  CHECK(send(2000, 0x0a000202, 12345, buf, -1) == -1);
  printf("bounds ready\n");
  one(2000, 3, 3, 'a');
  one(2000, 0, 8, 0);
  one(2000, 1, 8, 0);
  one(2000, 5, 8, 0);
  one(2000, 511, 512, 0);
  one(2000, 4, 4, 0);
  one(2000, 1, 4, 99);
  CHECK(recv(2000, &src, &sport, (char *)-1, 4) == -1);
  CHECK(recv(2000, &src, &sport, (char *)0, 4) == -1);
  printf("meta 10.0.2.2:12345 abc, lengths, truncation, copy errors OK\n");
  printf("fifo ready\n");
  one(2001, 1, 1, 200);
  for (int i = 1; i <= 16; i++) one(2000, 1, 1, i);
  printf("fifo drained\n");
  one(2000, 1, 1, 18);
  CHECK(bind(2002) == 0);
  printf("rebind ready\n");
  one(2001, 1, 1, 201);
  CHECK(unbind(2002) == 0 && bind(2002) == 0);
  printf("new generation\n");
  one(2002, 1, 1, 42);
  int pid = fork();
  CHECK(pid >= 0);
  if (pid == 0) {
    exit(recv(2002, &src, &sport, buf, 1) == -1 ? 0 : 1);
  }
  pause(2);
  CHECK(unbind(2002) == 0 && bind(2002) == 0);
  int status;
  CHECK(wait(&status) == pid && status == 0);
  CHECK(unbind(2002) == 0);
  printf("fifo 1..16 then 18, isolation, unbind wake OK\n");
  pid = fork();
  CHECK(pid >= 0);
  if (!pid) {
    reader(2001);
    exit(0);
  }
  printf("readers ready\n");
  reader(2000);
  CHECK(wait(&status) == pid && status == 0);
  CHECK(unbind(2000) == 0 && unbind(2001) == 0);
  printf("2 readers x 100 OK\n");
  for (int i = 0; i < 1000; i++) {
    CHECK(bind(2000) == 0);
    CHECK(send(2000, 0x0a000202, 12345, (char *)&i, 4) == 0);
    one(2000, 1, 1, i);
    CHECK(unbind(2000) == 0);
  }
  pause(2);
  netctl(3, 0, 0);
  printf("1000 bind/send/recv/unbind OK\n");
  exit(0);
}
