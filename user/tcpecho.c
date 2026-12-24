#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int port = argc > 1 ? atoi(argv[1]) : 9000;
  int limit = argc > 2 ? atoi(argv[2]) : 0;
  int s = tcp_socket();
  if (port < 1 || port > 65535 || tcp_bind(s, port) < 0 || tcp_listen(s) < 0) {
    fprintf(2, "tcpecho: listen failed\n");
    exit(1);
  }
  printf("tcpecho ready %d\n", port);
  for (int i = 0; !limit || i < limit; i++) {
    int c = tcp_accept(s);
    if (c < 0) exit(1);
    if (!i) netctl(3, 0, 0);
    char buf[512];
    int n, count = 0;
    while ((n = tcp_recv(c, buf, sizeof buf)) > 0) {
      if (tcp_send(c, buf, n) != n) {
        n = -1;
        break;
      }
      count += n;
    }
    tcp_close(c);
    printf("echo %d bytes=%d %s\n", i + 1, count, n == 0 ? "EOF" : "error");
  }
  tcp_close(s);
  exit(0);
}
