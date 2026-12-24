#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int port = argc > 1 ? atoi(argv[1]) : 9000;
  int total = argc > 2 ? atoi(argv[2]) : 4096;
  int s = tcp_socket();
  if (port < 1 || port > 65535 || total < 1 || total > 65536 ||
      tcp_connect(s, 0x0a000202, port) < 0) {
    fprintf(2, "tcpclient: connect failed\n");
    exit(1);
  }
  static char out[1024], in[1024];
  for (int i = 0; i < total;) {
    int n = total - i;
    if (n > sizeof out) n = sizeof out;
    for (int j = 0; j < n; j++) out[j] = (i+j)*37 + (i+j)/256;
    if (tcp_send(s, out, n) != n) goto fail;
    for (int got = 0; got < n;) {
      int k = tcp_recv(s, in+got, n-got);
      if (k <= 0) goto fail;
      got += k;
    }
    if (memcmp(in, out, n)) goto fail;
    i += n;
  }
  tcp_close(s);
  printf("tcpclient %d bytes OK\n", total);
  exit(0);
fail:
  fprintf(2, "tcpclient: stream error\n");
  exit(1);
}
