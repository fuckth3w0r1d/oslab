// Physical memory layout

// qemu -machine virt is set up like this,
// based on qemu's hw/riscv/virt.c:
//
// 00001000 -- boot ROM, provided by qemu
// 02000000 -- CLINT
// 0C000000 -- PLIC
// 10000000 -- uart0
// 10001000 -- virtio disk
// 80000000 -- qemu's boot ROM loads the kernel here,
//             then jumps here.
// unused RAM after 80000000.

// the kernel uses physical memory thus:
// 80000000 -- entry.S, then kernel text and data
// end -- start of kernel page allocation area
// PHYSTOP -- end RAM used by the kernel

// qemu puts UART registers here in physical memory.
#define UART0     0x10000000L
#define UART0_IRQ 10

// virtio mmio interface
#define VIRTIO0     0x10001000
#define VIRTIO0_IRQ 1

// core-local interrupt controller (CLINT)
#define CLINT_BASE  0x02000000L
#define CLINT(hart) (CLINT_BASE + (hart) * 4)

// qemu puts platform-level interrupt controller (PLIC) here.
#define PLIC                 0x0c000000L
#define PLIC_PRIORITY        (PLIC + 0x0)
#define PLIC_PENDING         (PLIC + 0x1000)
#define PLIC_SENABLE(hart)   (PLIC + 0x2080 + (hart) * 0x100)
#define PLIC_SPRIORITY(hart) (PLIC + 0x201000 + (hart) * 0x2000)
#define PLIC_SCLAIM(hart)    (PLIC + 0x201004 + (hart) * 0x2000)

// the kernel expects there to be RAM
// for use by the kernel and user pages
// from physical address 0x80000000 to PHYSTOP.
#define KERNBASE 0x80000000L
// 主要可用内存到 192MB；其上是留给超级页的 64MB 区域。
#define MEMSTOP (KERNBASE + 192 * 1024 * 1024)
#define PHYSTOP (KERNBASE + 256 * 1024 * 1024)

// 用户与内核页表在同一虚拟地址映射的跳板页，位于最高地址。
#define TRAMPOLINE (MAXVA - PGSIZE)

// 陷阱页紧贴在跳板页下方；共享页位于陷阱页之下，用户可用内存上界为 UTOP。
#define TRAPFRAME (TRAMPOLINE - PGSIZE)
#define USYSCALL  (TRAPFRAME - PGSIZE)
#define KINFO     (USYSCALL - PGSIZE)
#define UTOP      (KINFO)

// 内核栈在内核页表中从陷阱页之下开始，每个进程两页（一页栈，一页保护页）。
#define KSTACK(p) (TRAPFRAME - ((p) + 1) * 2 * PGSIZE)

// User memory layout.
// Address zero first:
//   text
//   original data and bss
//   fixed-size stack
//   expandable heap
//   ...
//   KINFO, USYSCALL (read-only pages shared with the kernel)
//   TRAPFRAME (p->trapframe, used by the trampoline)
//   TRAMPOLINE (the same page as in the kernel)

#ifndef __ASSEMBLER__

struct usyscall {
  int pid;
  uint64 stack_guard;
};

struct kinfo {
  volatile uint64 seq;      // 顺序锁，读取时检查是否变化
  uint64 ticks;             // 时钟中断计数
  uint64 syscalls;          // 系统调用总数
  uint64 freemem;           // 空闲物理内存字节数
  uint64 nproc;             // 已用进程数
  uint64 nsuperfree;        // 空闲用户超级页数
  uint64 cpus;              // CPU 数量
  uint64 reserved[9];
};

#endif
