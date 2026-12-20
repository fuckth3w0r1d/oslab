#include "kernel/types.h"
#include "user/user.h"

static uint64 global_marker = 0x1122334455667788ULL;

static void __attribute__((noinline))
write_beyond_buffer(volatile char *dst, int count)
{
  for (int i = 0; i < count; i++)
    dst[i] = 0x41;
}

static int __attribute__((noinline))
test_stack_guard(void)
{
  volatile char buf[32];
  write_beyond_buffer(buf, 40);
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
  printf("roppoc: returned without canary check\n");
  exit(0);
}
