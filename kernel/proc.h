struct usyscall;
struct kinfo;

// 虚拟内存区域（VMA）：由 mmap 创建的文件映射。
struct vma {
  int used;
  uint64 addr;       // 起始虚拟地址（页对齐）
  uint64 length;     // 长度（页对齐）
  int prot;          // PROT_READ/PROT_WRITE/PROT_EXEC
  int flags;         // MAP_SHARED / MAP_PRIVATE
  uint64 offset;     // 文件内起始偏移
  struct file *file; // 映射持有的文件引用
};

// Saved registers for kernel context switches.
struct context {
  uint64 ra;
  uint64 sp;

  // callee-saved
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 s9;
  uint64 s10;
  uint64 s11;
};

#define NPRIO       4   // 多级反馈队列层数，0 为最高优先级
#define BOOST_TICKS 50  // 每隔多少个时钟滴答做一次老化提升

// 每个 CPU 一个运行队列，每层一个链表。
struct runq {
  struct spinlock lock;
  struct proc *head[NPRIO];
  struct proc *tail[NPRIO];
};

// Per-CPU state.
struct cpu {
  struct proc *proc;      // The process running on this cpu, or null.
  struct context context; // swtch() here to enter scheduler().
  struct runq rq;         // 等待在本 CPU 上的进程
  int noff;               // Depth of push_off() nesting.
  int intena;             // Were interrupts enabled before push_off()?
  int resched;            // 需要立刻重新调度
  uint boost_seen;        // 已经应用到的老化轮次
};

extern struct cpu cpus[NCPU];

// per-process data for the trap handling code in trampoline.S.
// sits in a page by itself just under the trampoline page in the
// user page table. not specially mapped in the kernel page table.
// uservec in trampoline.S saves user registers in the trapframe,
// then initializes registers from the trapframe's
// kernel_sp, kernel_hartid, kernel_satp, and jumps to kernel_trap.
// prepare_return() and userret in trampoline.S set up
// the trapframe's kernel_*, restore user registers from the
// trapframe, switch to the user page table, and enter user space.
struct trapframe {
  /*   0 */ uint64 kernel_satp;   // kernel page table
  /*   8 */ uint64 kernel_sp;     // top of process's kernel stack
  /*  16 */ uint64 kernel_trap;   // usertrap()
  /*  24 */ uint64 epc;           // saved user program counter
  /*  32 */ uint64 kernel_hartid; // saved kernel tp
  /*  40 */ uint64 ra;
  /*  48 */ uint64 sp;
  /*  56 */ uint64 gp;
  /*  64 */ uint64 tp;
  /*  72 */ uint64 t0;
  /*  80 */ uint64 t1;
  /*  88 */ uint64 t2;
  /*  96 */ uint64 s0;
  /* 104 */ uint64 s1;
  /* 112 */ uint64 a0;
  /* 120 */ uint64 a1;
  /* 128 */ uint64 a2;
  /* 136 */ uint64 a3;
  /* 144 */ uint64 a4;
  /* 152 */ uint64 a5;
  /* 160 */ uint64 a6;
  /* 168 */ uint64 a7;
  /* 176 */ uint64 s2;
  /* 184 */ uint64 s3;
  /* 192 */ uint64 s4;
  /* 200 */ uint64 s5;
  /* 208 */ uint64 s6;
  /* 216 */ uint64 s7;
  /* 224 */ uint64 s8;
  /* 232 */ uint64 s9;
  /* 240 */ uint64 s10;
  /* 248 */ uint64 s11;
  /* 256 */ uint64 t3;
  /* 264 */ uint64 t4;
  /* 272 */ uint64 t5;
  /* 280 */ uint64 t6;
};

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

// Per-process state
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state; // Process state
  void *chan;           // If non-zero, sleeping on chan
  int killed;           // If non-zero, have been killed
  int xstate;           // Exit status to be returned to parent's wait
  int pid;              // Process ID

  // wait_lock must be held when using this:
  struct proc *parent; // Parent process

  // these are private to the process, so p->lock need not be held.
  uint64 kstack;               // Virtual address of kernel stack
  uint64 sz;                   // Size of process memory (bytes)
  pagetable_t pagetable;       // User page table
  struct trapframe *trapframe; // data page for trampoline.S
  struct trapframe *saved_tf;  // sigalarm 触发前的现场
  struct context context;      // swtch() here to run process
  struct file *ofile[NOFILE];  // Open files
  struct inode *cwd;           // Current directory
  char name[16];               // Process name (debugging)

  struct usyscall *usyscall; // 与用户共享的 pid 页
  struct kinfo *kinfo;       // 与用户共享的内核信息页
  struct vma vmas[MAXVMA];    // 文件映射区域

  uint64 trace_mask;    // 需要跟踪的系统调用位图
  uint64 sandbox_mask;  // 需要拒绝的系统调用位图
  char sandbox_path[MAXPATH]; // 被允许的路径，空串表示不开放

  int alarm_ticks;      // 闹钟间隔，0 表示关闭
  uint64 alarm_handler; // 闹钟处理函数
  int alarm_passed;     // 已经过的滴答数
  int alarm_active;     // 是否正在执行处理函数

  // 运行队列相关：进程在运行队列上时由队列锁保护，运行时由 p->lock 保护。
  int prio;           // 当前队列层
  int remaining;      // 本时间片剩余滴答
  int ticks_used;     // 上次换层以来使用的滴答
  int cpu;            // 上次运行的 CPU，-1 表示从未运行
  struct proc *qnext; // 同一层的下一个进程
  int onq;            // 是否已在某个 CPU 的运行队列里
};
