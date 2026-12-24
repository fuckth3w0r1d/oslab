#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if (argc != 2) goto usage;
  char *s = argv[1];
  uint ip = 0;
  for (int i = 0; i < 4; i++) {
    if (*s < '0' || *s > '9') goto usage;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
      v = v * 10 + *s++ - '0';
      if (v > 255) goto usage;
    }
    ip = (ip << 8) | v;
    if (i < 3 && *s++ != '.') goto usage;
  }
  if (*s) goto usage;
  int ok = 0;
  for (int i = 1; i <= 4; i++) {
    int start = uptime();
    int good = netctl(1, ip, i) == 0;
    printf("%s icmp_seq=%d %s elapsed=%d ticks\n", argv[1], i,
           good ? "reply" : "timeout", uptime() - start);
    ok += good;
  }
  printf("ICMP: 4 attempts, %d received\n", ok);
  exit(ok != 4);
usage:
  fprintf(2, "usage: ping a.b.c.d\n");
  exit(1);
}
