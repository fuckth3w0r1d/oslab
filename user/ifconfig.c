#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  exit(netctl(4, 0, 0) < 0);
}
