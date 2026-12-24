#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  exit(netctl(2, 0, 0) < 0);
}
