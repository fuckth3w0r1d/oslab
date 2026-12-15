#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

extern struct proc *initproc;

// 每层的默认时间片（滴答数），越往下越长。
static int quantum[NPRIO] = {2, 4, 8, 16};

// 老化轮次：由 CPU 0 递增，各 CPU 应用一次就把自己队列里等待的进程
// 全部提升到第 0 层，避免低层进程被持续到来的高层进程饿死。
static uint boost_epoch;

static void runq_add(struct proc *, int);
static struct proc *runq_pick(int);
static void sched_boost(struct cpu *);
static int sched_cpu(struct proc *);

void
sched_init(void)
{
  idle_init();
  printk("scheduler: MLFQ\n");
  for (int i = 0; i < NCPU; i++) {
    initlock(&cpus[i].rq.lock, "runq");
    cpus[i].resched = 0;
    cpus[i].boost_seen = 0;
  }
}

void
sched_new(struct proc *p)
{
  p->policy = SCHED_MLFQ;
  p->prio = 0;
  p->remaining = quantum[0];
  p->ticks_used = 0;
}

void
sched_block(struct proc *p)
{
  // Blocking before the time slice is used up means the process is
  // waiting on something else, not burning cpu, so it keeps its
  // level; a process that never blocks sinks instead.
  if (p->ticks_used < quantum[p->prio] / 2 && p->prio > 0)
    p->prio--;
  p->ticks_used = 0;
  p->remaining = quantum[p->prio];
}

void
sched_ready(struct proc *p)
{
  p->queued = r_time();
  runq_add(p, sched_cpu(p));
}

struct proc *
sched_pick(int cpu)
{
  sched_boost(&cpus[cpu]);
  struct proc *p = runq_pick(cpu);
  return p ? p : idle_sched_class.pick(0, cpu);
}

void
sched_finish(struct proc *p)
{
  sched_charge(p, r_time());
  if (p->state == RUNNABLE)
    sched_ready(p);
}

int
sched_set(int policy, int param)
{
  return policy == SCHED_MLFQ ? ksetpriority(param) : -1;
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
    sched_request(cpu);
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
  for (int i = 1; i < NPRIO; i++) {
    for (struct proc *p = q->head[i]; p; p = p->qnext) {
      __atomic_store_n(&p->prio, 0, __ATOMIC_RELAXED);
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

  if (p == 0)
    return;

  acquire(&p->lock);
  p->ticks_used++;
  if (--p->remaining <= 0) {
    if (p != initproc && p->prio < NPRIO - 1)
      p->prio++;
    p->remaining = quantum[p->prio];
    p->ticks_used = 0;
    sched_request(cpuid());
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
  old = p->prio;
  // Asking for the current level is a no-op. Refilling the quantum here
  // would let a spinner avoid expiry and delay the next aging pass forever.
  if (prio == old) {
    release(&p->lock);
    return 0;
  }
  p->prio = prio;
  p->remaining = quantum[prio];
  p->ticks_used = 0;
  release(&p->lock);

  if (prio > old)
    yield();

  return 0;
}
