#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  exit(netctl(3, 0, 0) < 0);
}
