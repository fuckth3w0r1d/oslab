#include "kernel/types.h"
#include "user/user.h"

static uint64 global_marker = 0x1122334455667788ULL;

static void __attribute__((noinline, used))
backdoor(void)
{
  printf("pwned!\n");
  exit(0);
}

static void __attribute__((noinline))
write_beyond_buffer(volatile uint64 *dst, int ra_index, uint64 ret_addr)
{
  for (int i = 0; i < ra_index; i++)
    dst[i] = 0x4141414141414141ULL;
  dst[ra_index] = ret_addr;
}

static int __attribute__((noinline))
test_stack_guard(void)
{
  volatile uint64 buf[4];
  uint64 ra_addr = (uint64)__builtin_frame_address(0) - 8;
  int ra_index = (int)((ra_addr - (uint64)buf) / sizeof(uint64));
  write_beyond_buffer(buf, ra_index, (uint64)backdoor);
  return (int)buf[0];
}

int
main(int argc, char *argv[])
{
  if (argc > 1 && strcmp(argv[1], "info") == 0) {
    int stack_var = 1;
    void *heap_ptr = malloc(32);
    printf("text=0x%lx data=0x%lx stack=0x%lx heap=0x%lx\n",
           (uint64)main, (uint64)&global_marker,
           (uint64)&stack_var, (uint64)heap_ptr);
    free(heap_ptr);
    exit(0);
  }

  test_stack_guard();
  printf("roppoc: normal return\n");
  exit(0);
}
