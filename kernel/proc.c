#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// 已经启动的 CPU 个数，由 main() 在每次启动 hart 时递增。
int ncpu_online = 1;

// 每层的默认时间片（滴答数），越往下越长。
static int quantum[NPRIO] = {2, 4, 8, 16};

// 老化轮次：由 CPU 0 递增，各 CPU 应用一次就把自己队列里等待的进程
// 全部提升到第 0 层，避免低层进程被持续到来的高层进程饿死。
static uint boost_epoch;

static void runq_add(struct proc *, int);
static struct proc *runq_pick(int);
static void sched_boost(struct cpu *);
static int sched_cpu(struct proc *);

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if (pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int)(p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;

  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  for (int i = 0; i < NCPU; i++) {
    initlock(&cpus[i].rq.lock, "runq");
    cpus[i].resched = 0;
    cpus[i].boost_seen = 0;
  }
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
    p->state = UNUSED;
    p->kstack = KSTACK((int)(p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu *
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;

  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(void)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // sigalarm 用到的现场保存页。
  if ((p->saved_tf = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // 与用户只读共享的 pid 页。
  if ((p->usyscall = (struct usyscall *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  memset(p->usyscall, 0, PGSIZE);
  p->usyscall->pid = p->pid;

  // 与用户只读共享的内核信息页。
  if ((p->kinfo = (struct kinfo *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  memset((void *)p->kinfo, 0, PGSIZE);
  p->kinfo->cpus = ncpu_online;

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if (p->pagetable == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  p->uid = 0;
  p->heap_start = 0;
  p->trace_mask = 0;
  p->sandbox_mask = 0;
  p->sandbox_path[0] = 0;
  p->alarm_ticks = 0;
  p->alarm_handler = 0;
  p->alarm_passed = 0;
  p->alarm_active = 0;
  p->prio = 0;
  p->remaining = quantum[0];
  p->ticks_used = 0;
  p->cpu = -1;
  p->qnext = 0;
  p->onq = 0;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->saved_tf)
    kfree((void *)p->saved_tf);
  p->saved_tf = 0;
  if (p->usyscall)
    kfree((void *)p->usyscall);
  p->usyscall = 0;
  if (p->kinfo)
    kfree((void *)p->kinfo);
  p->kinfo = 0;
  if (p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->heap_start = 0;
  p->pid = 0;
  p->uid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->onq = 0;
  p->trace_mask = 0;
  p->sandbox_mask = 0;
  p->sandbox_path[0] = 0;
  p->alarm_ticks = 0;
  p->alarm_handler = 0;
  p->alarm_passed = 0;
  p->alarm_active = 0;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline, trapframe and the two shared pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if (mappages(pagetable, TRAPFRAME, PGSIZE, (uint64)(p->trapframe),
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  if (mappages(pagetable, USYSCALL, PGSIZE, (uint64)p->usyscall,
               PTE_R | PTE_U) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmunmap(pagetable, TRAPFRAME, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  if (mappages(pagetable, KINFO, PGSIZE, (uint64)p->kinfo, PTE_R | PTE_U) <
      0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmunmap(pagetable, TRAPFRAME, 1, 0);
    uvmunmap(pagetable, USYSCALL, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmunmap(pagetable, USYSCALL, 1, 0);
  uvmunmap(pagetable, KINFO, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;

  p->cwd = namei("/");

  p->state = RUNNABLE;
  runq_add(p, sched_cpu(p));
  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if (n > 0) {
    if (sz + n > UTOP) {
      return -1;
    }
    if ((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if (n < 0) {
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if ((np = allocproc()) == 0) {
    return -1;
  }

  // Copy user memory from parent to child.
  if (uvmcopy(p->pagetable, np->pagetable, p->sz) < 0) {
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;
  np->heap_start = p->heap_start;
  np->uid = p->uid;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // 跟踪与沙箱限制同样被继承。
  np->trace_mask = p->trace_mask;
  np->sandbox_mask = p->sandbox_mask;
  safestrcpy(np->sandbox_path, p->sandbox_path, sizeof(np->sandbox_path));

  // increment reference counts on open file descriptors.
  for (i = 0; i < NOFILE; i++)
    if (p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  runq_add(np, sched_cpu(np));
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for (pp = proc; pp < &proc[NPROC]; pp++) {
    if (pp->parent == p) {
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if (p == initproc)
    panic("init exiting");

  // Close all open files.
  for (int fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd]) {
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);

  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    // Scan through table looking for exited children.
    havekids = 0;
    for (pp = proc; pp < &proc[NPROC]; pp++) {
      if (pp->parent == p) {
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if (pp->state == ZOMBIE) {
          // Found one.
          pid = pp->pid;
          if (addr != 0 &&
              copyout(p->pagetable, p->sz, addr, (char *)&pp->xstate,
                      sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          pp->parent = 0;
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if (!havekids || killed(p)) {
      release(&wait_lock);
      return -1;
    }

    // Wait for a child to exit.
    sleep_prepare(p); //DOC: wait-sleep
    release(&wait_lock);
    sleep();
    acquire(&wait_lock);
  }
}

// Per-CPU process scheduler: each CPU 只从自己的多级队列取进程，
// 队列空时从其他 CPU 尾部偷一个。
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for (;;) {
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    c->resched = 0;
    sched_boost(c);

    p = runq_pick(cpuid());
    if (p == 0) {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
      continue;
    }

    acquire(&p->lock);
    if (p->state != RUNNABLE)
      panic("runq");
    p->state = RUNNING;
    p->cpu = cpuid();
    c->proc = p;

    swtch(&c->context, &p->context);

    // Don't re-enable interrupts on release.
    mycpu()->intena = 0;

    // Process is done running for now. It is the process's job to
    // change p->state before coming back; if it only gave up the cpu,
    // put it back on the queue of the cpu it ran on.
    c->proc = 0;
    if (p->state == RUNNABLE)
      runq_add(p, cpuid());
    release(&p->lock);
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if (!holding(&p->lock))
    panic("sched p->lock");
  if (mycpu()->noff != 1)
    panic("sched locks");
  if (p->state == RUNNING)
    panic("sched RUNNING");
  if (intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (__atomic_load_n(&first, __ATOMIC_ACQUIRE)) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    // ensure other cores see first=0.
    __atomic_store_n(&first, 0, __ATOMIC_RELEASE);

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){"/init", 0});
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Register current process as waiting for wakeups on chan.
void
sleep_prepare(void *chan)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (chan == 0)
    panic("sleep_prepare: zero chan");
  p->chan = chan;
  release(&p->lock);
}

// Put the thread to sleep.  Assumes sleep_prepare() was called before.
// If the channel registered by sleep_prepare() has been woken up in
// the meantime, do not go to sleep, and instead return immediately.
void
sleep(void)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (p->chan != 0) {
    // Blocking before the time slice is used up means the process is
    // waiting on something else, not burning cpu, so it keeps its
    // level; a process that never blocks sinks instead.
    if (p->ticks_used < quantum[p->prio] / 2 && p->prio > 0)
      p->prio--;
    p->ticks_used = 0;
    p->remaining = quantum[p->prio];

    p->state = SLEEPING;
    sched();
  }
  release(&p->lock);
}

// Return the cpu a woken process should be queued on: the one it last
// ran on, so that its cache content is still warm, else this cpu.
static int
sched_cpu(struct proc *p)
{
  int id = p->cpu;
  if (id < 0 || id >= NCPU)
    return cpuid();
  return id;
}

// Append p to level p->prio of the run queue of cpu. Caller must hold
// p->lock and must not hold any run queue lock.
static void
runq_add(struct proc *p, int cpu)
{
  struct runq *q = &cpus[cpu].rq;
  int i = p->prio;

  // 同一个进程同一时刻只能在一个 CPU 的队列里，用原子标志去重。
  if (__atomic_exchange_n(&p->onq, 1, __ATOMIC_ACQ_REL) != 0)
    return;

  if (i < 0)
    i = 0;
  if (i >= NPRIO)
    i = NPRIO - 1;

  acquire(&q->lock);
  p->qnext = 0;
  if (q->tail[i])
    q->tail[i]->qnext = p;
  else
    q->head[i] = p;
  q->tail[i] = p;
  release(&q->lock);

  // Preempt the process running on that cpu if it has a lower priority.
  struct proc *rp = __atomic_load_n(&cpus[cpu].proc, __ATOMIC_ACQUIRE);
  if (rp && __atomic_load_n(&rp->prio, __ATOMIC_RELAXED) > i)
    __atomic_store_n(&cpus[cpu].resched, 1, __ATOMIC_RELEASE);
}

// Lift every process waiting on this cpu to level 0, at most once per
// aging epoch.
static void
sched_boost(struct cpu *c)
{
  struct runq *q = &c->rq;
  uint epoch = __atomic_load_n(&boost_epoch, __ATOMIC_ACQUIRE);

  if (c->boost_seen == epoch)
    return;

  acquire(&q->lock);
  for (int i = NPRIO - 1; i >= 1; i--) {
    for (struct proc *p = q->head[i]; p; p = p->qnext) {
      p->prio = 0;
      p->remaining = quantum[0];
      p->ticks_used = 0;
    }
    if (q->head[i]) {
      if (q->tail[0])
        q->tail[0]->qnext = q->head[i];
      else
        q->head[0] = q->head[i];
      q->tail[0] = q->tail[i];
      q->head[i] = 0;
      q->tail[i] = 0;
    }
  }
  release(&q->lock);

  c->boost_seen = epoch;
}

// Take the highest priority process waiting on cpu, then steal from the
// other cpus if this one has nothing to run.
static struct proc *
runq_pick(int cpu)
{
  struct runq *q = &cpus[cpu].rq;
  struct proc *p = 0;

  acquire(&q->lock);
  for (int i = 0; i < NPRIO; i++) {
    if (q->head[i] == 0)
      continue;
    p = q->head[i];
    q->head[i] = p->qnext;
    if (q->head[i] == 0)
      q->tail[i] = 0;
    p->qnext = 0;
    __atomic_store_n(&p->onq, 0, __ATOMIC_RELEASE);
    break;
  }
  release(&q->lock);

  if (p)
    return p;

  // Work stealing: take the tail of the lowest level of another cpu, so
  // that the processes that waited longest move and the victim keeps
  // the ones it is about to run.
  for (int k = 1; k < NCPU; k++) {
    struct runq *v = &cpus[(cpu + k) % NCPU].rq;

    acquire(&v->lock);
    for (int i = NPRIO - 1; i >= 0 && p == 0; i--) {
      if (v->head[i] == 0)
        continue;
      struct proc *prev = 0;
      struct proc *t = v->head[i];
      while (t->qnext) {
        prev = t;
        t = t->qnext;
      }
      if (prev)
        prev->qnext = 0;
      else
        v->head[i] = 0;
      v->tail[i] = prev;
      t->qnext = 0;
      __atomic_store_n(&t->onq, 0, __ATOMIC_RELEASE);
      p = t;
    }
    release(&v->lock);

    if (p)
      return p;
  }

  return 0;
}

void
sched_tick(void)
{
  struct proc *p = myproc();
  struct cpu *c = mycpu();

  if (p == 0)
    return;

  acquire(&p->lock);
  p->ticks_used++;
  if (--p->remaining <= 0) {
    if (p != initproc && p->prio < NPRIO - 1)
      p->prio++;
    p->remaining = quantum[p->prio];
    p->ticks_used = 0;
    c->resched = 1;
  }
  release(&p->lock);
}

void
sched_boost_epoch(void)
{
  __atomic_fetch_add(&boost_epoch, 1, __ATOMIC_RELEASE);
}

int
ksetpriority(int prio)
{
  struct proc *p = myproc();
  int old;

  if (prio < 0 || prio >= NPRIO)
    return -1;

  acquire(&p->lock);
  if (p->uid != 0 && prio < p->prio) {
    release(&p->lock);
    return -1;
  }
  old = p->prio;
  p->prio = prio;
  if (prio > old) {
    p->remaining = quantum[prio];
    p->ticks_used = 0;
  } else if (p->remaining > quantum[prio]) {
    p->remaining = quantum[prio];
  }
  release(&p->lock);

  if (prio > old)
    yield();

  return 0;
}

// 返回已分配的进程数（含非 UNUSED 的槽位），供 kinfo 使用。
int
nproc(void)
{
  int n = 0;
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED)
      n++;
    release(&p->lock);
  }
  return n;
}

// Wake up all processes sleeping on channel chan.
void
wakeup(void *chan)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->chan == chan) {
      // If the process is waiting for wakeups on this channel,
      // signal that the wakeup happened by clearing p->chan.
      p->chan = 0;

      // If this waiting process has gotten so far as to actually
      // go to sleep, also set it back to RUNNING.
      if (p->state == SLEEPING) {
        p->state = RUNNABLE;
        runq_add(p, sched_cpu(p));
      }
    }
    release(&p->lock);
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->pid == pid) {
      p->killed = 1;
      if (p->state == SLEEPING) {
        // Wake process from sleep().
        p->state = RUNNABLE;
        runq_add(p, sched_cpu(p));
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;

  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if (user_dst) {
    return copyout(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if (user_src) {
    return copyin(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove(dst, (char *)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printk("%d %s %s prio %d\n", p->pid, state, p->name, p->prio);
  }
}
