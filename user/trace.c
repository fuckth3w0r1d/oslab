#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static int
parse_u64(const char *s, uint64 *out)
{
  uint64 v = 0;

  if (s == 0 || *s == 0)
    return -1;
  for (; *s; s++) {
    if (*s < '0' || *s > '9')
      return -1;
    uint64 d = (uint64)(*s - '0');
    if (v > ((~(uint64)0) - d) / 10)
      return -1;
    v = v * 10 + d;
  }
  *out = v;
  return 0;
}

int
main(int argc, char *argv[])
{
  int i;
  uint64 mask;
  char *nargv[MAXARG];

  if (argc < 3 || parse_u64(argv[1], &mask) < 0) {
    fprintf(2, "Usage: %s mask command\n", argv[0]);
    exit(1);
  }

  if (trace(mask) < 0) {
    fprintf(2, "%s: trace failed\n", argv[0]);
    exit(1);
  }
  
  for(i = 2; i < argc && i < MAXARG; i++){
    nargv[i-2] = argv[i];
  }
  nargv[argc-2] = 0;
  exec(nargv[0], nargv);
  printf("trace: exec failed\n");
  exit(0);
}

