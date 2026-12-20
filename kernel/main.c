#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "defs.h"

volatile static int started = 0;
extern uint64 __stack_chk_guard;

// start() jumps here in supervisor mode on all CPUs.
void __attribute__((no_stack_protector))
main()
{
  if (cpuid() == 0) {
    uint64 guard = krand64() & ~0xffULL;
    if (guard == 0)
      guard = 0x7162534435261700ULL;
    __stack_chk_guard = guard;
    consoleinit();
    statsinit();
    printkinit();
    printk("\n");
    printk("xv6 kernel is booting\n");
    printk("\n");
    kinit();            // physical page allocator
    kvminit();          // create kernel page table
    kvminithart();      // turn on paging
    procinit();         // process table
    trapinit();         // trap vectors
    trapinithart();     // install kernel trap vector
    plicinit();         // set up interrupt controller
    plicinithart();     // ask PLIC for device interrupts
    binit();            // buffer cache
    iinit();            // inode table
    fileinit();         // file table
    virtio_disk_init(); // emulated hard disk
    kcowreserve();      // 为写时复制留出专用页
    userinit();         // first user process

    __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
  } else {
    while (__atomic_load_n(&started, __ATOMIC_ACQUIRE) == 0)
      ;

    printk("hart %d starting\n", cpuid());
    kvminithart();  // turn on paging
    trapinithart(); // install kernel trap vector
    plicinithart(); // ask PLIC for device interrupts
    __atomic_add_fetch(&ncpu_online, 1, __ATOMIC_RELEASE);
  }

  scheduler();
}
