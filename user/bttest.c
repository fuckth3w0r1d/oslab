// Backtrace 与定时器工具：先打印当前进程的内核调用栈，再验证
// sigalarm 能按固定间隔重复触发处理函数。
// 定时器只在进程运行时计时，因此这里用忙等而不是 pause()。

#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static volatile int count;

static void
handler(void)
{
  count++;
  sigreturn();
}

int
main(int argc, char *argv[])
{
  backtrace();

  printf("bttest: setting alarm every 2 ticks\n");
  count = 0;
  sigalarm(2, handler);

  int start = uptime();
  while (uptime() - start < 30)
    ;
  sigalarm(0, 0);

  if (count < 2) {
    printf("bttest: FAIL handler fired %d times\n", count);
    exit(1);
  }

  printf("bttest: handler fired %d times\n", count);
  printf("bttest: OK\n");
  exit(0);
}
