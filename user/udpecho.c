#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  char buf[512];
  uint src;
  ushort sport;
  int port = argc > 1 ? atoi(argv[1]) : 2000;
  if (port <= 0 || port > 65535 || bind(port) < 0) {
    fprintf(2, "udpecho: bind failed\n");
    exit(1);
  }

  printf("udpecho: ready on %d\n", port);
  for (;;) {
    int n = recv(port, &src, &sport, buf, sizeof(buf));
    if (n < 0)
      break;
    if (send(port, src, sport, buf, n) < 0) {
      fprintf(2, "udpecho: send failed\n");
      break;
    }
  }
  unbind(port);
  exit(1);
}
