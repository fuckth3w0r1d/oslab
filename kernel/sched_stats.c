#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

extern struct proc proc[NPROC];

static uint64
weighted(struct proc *p, uint64 elapsed)
{
  return p->policy == SCHED_FAIR ? elapsed * SCHED_WEIGHT / p->weight : 0;
}

// Charge every dispatch, including short bursts that end before a tick.
// p->lock is held. CLASS also holds the queue lock for FAIR accounting.
void
sched_charge(struct proc *p, uint64 now)
{
  uint64 elapsed = now - p->started;
  p->runtime += elapsed;
  p->vruntime += weighted(p, elapsed);
  p->started = now;
}

// Take a consistent snapshot of one row. Never hold a process or runqueue
// lock across copyout: the destination may itself need a lazy or COW fault.
static int
snapshot(struct proc *p, int pid, struct schedinfo *out)
{
  acquire(&p->lock);
  if (p->state == UNUSED || p->state == USED || (pid && p->pid != pid)) {
    release(&p->lock);
    return 0;
  }
  uint64 now = r_time();
  uint64 delta = p->state == RUNNING ? now - p->started : 0;
  memset(out, 0, sizeof(*out));
  out->pid = p->pid;
  out->policy = p->policy;
  out->prio = __atomic_load_n(&p->prio, __ATOMIC_RELAXED);
  out->weight = p->weight;
  out->cpu = p->cpu;
  out->state = p->state;
  out->runtime = p->runtime + delta;
  out->vruntime = p->vruntime + weighted(p, delta);
  out->switches = p->switches;
  out->waittime = p->waittime + (p->state == RUNNABLE ? now - p->queued : 0);
  safestrcpy(out->name, p->name, sizeof(out->name));
  release(&p->lock);
  return 1;
}

int
sched_read(int pid, uint64 dst, int cap)
{
  struct proc *self = myproc();
  struct schedinfo row;
  int n = 0, online = __atomic_load_n(&ncpu_online, __ATOMIC_ACQUIRE);
  if (cap <= 0 || cap > NPROC + NCPU || dst >= self->sz)
    return -1;
  for (int i = 0; i < NPROC + (pid ? 0 : online) && n < cap; i++) {
    struct proc *p = i < NPROC ? &proc[i] : idle_at(i - NPROC);
    if (!snapshot(p, pid, &row))
      continue;
    if (sizeof(row) > self->sz - dst ||
        copyout(self->pagetable, self->sz, dst, (char *)&row, sizeof(row)) < 0)
      return -1;
    dst += sizeof(row);
    n++;
  }
  return n;
}
