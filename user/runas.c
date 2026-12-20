#include "kernel/types.h"
#include "user/user.h"

static int
parse_uid(const char *s, int *out)
{
  int v = 0;

  if (s == 0 || *s == 0)
    return -1;
  for (; *s; s++) {
    if (*s < '0' || *s > '9')
      return -1;
    v = v * 10 + (*s - '0');
    if (v > 255)
      return -1;
  }
  *out = v;
  return 0;
}

int
main(int argc, char *argv[])
{
  int uid;

  if (argc < 3 || parse_uid(argv[1], &uid) < 0) {
    fprintf(2, "usage: runas uid command [args...]\n");
    exit(1);
  }
  if (setuid(uid) < 0) {
    fprintf(2, "runas: setuid(%d) failed\n", uid);
    exit(1);
  }
  exec(argv[2], &argv[2]);
  fprintf(2, "runas: exec %s failed\n", argv[2]);
  exit(1);
}
