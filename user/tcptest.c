#include "kernel/types.h"
#include "user/user.h"
#define CHECK(x) do { if (!(x)) { printf("tcptest failed %d\n", __LINE__); exit(1); } } while (0)

int
main(int argc, char **argv)
{
  if (argc > 1) {
    int l = tcp_socket();
    CHECK(tcp_bind(l, 8080) == 0 && tcp_listen(l) == 0);
    printf("window ready\n");
    int c = tcp_accept(l);
    CHECK(c > 0);
    pause(10);
    static char buf[2048];
    int got = 0;
    while (got < 2048) {
      int n = tcp_recv(c, buf+got, 2048-got);
      CHECK(n > 0);
      got += n;
    }
    for (int i=0; i<2048; i++) CHECK((uchar)buf[i] == (uchar)i);
    CHECK(tcp_send(c, "OK", 2) == 2);
    CHECK(tcp_recv(c, buf, 1) == 0);
    tcp_close(c);
    tcp_close(l);
    printf("window OK\n");
    exit(0);
  }
  int a[48], status;
  for (int i=0; i<48; i++) CHECK((a[i]=tcp_socket())>0);
  CHECK(tcp_socket()==-1);
  CHECK(tcp_bind(a[0],8080)==0 && tcp_bind(a[1],8080)==-1);
  CHECK(tcp_send(a[0],"x",1)==-1);
  int pid=fork();
  CHECK(pid>=0);
  if (!pid) exit(tcp_close(a[0]) != -1);
  CHECK(wait(&status)==pid && !status);
  for(int i=0; i<48; i++) CHECK(tcp_close(a[i])==0);
  int s=tcp_socket();
  CHECK(s>0 && tcp_close(a[0])==-1 && tcp_close(s)==0);
  pid=fork();
  CHECK(pid>=0);
  if(!pid) {
    int l=tcp_socket();
    CHECK(tcp_bind(l,8080)==0 && tcp_listen(l)==0);
    tcp_accept(l);
    exit(1);
  }
  pause(3);
  CHECK(kill(pid)==0 && wait(&status)==pid);
  s=tcp_socket();
  CHECK(tcp_bind(s,8080)==0 && tcp_close(s)==0);
  printf("48 slots, conflict, stale handle, fork, kill and exit OK\n");
  exit(0);
}
