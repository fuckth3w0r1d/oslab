#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

// A pinned kernel task per hart, with a separate stack and context. These
// descriptors never enter proc[], so fork/wait/kill cannot touch an idle task.
static struct proc idle[NCPU];
static char stacks[NCPU][PGSIZE] __attribute__((aligned(16)));

static void
idle_loop(void)
{
  struct cpu *c = mycpu();
  struct proc *p = &idle[cpuid()];
  for (;;) {
    // As in xv6's scheduler, keep SIE off until after WFI to avoid losing
    // an interrupt between checking the queues and going to sleep.
    asm volatile("wfi");
    swtch(&p->context, &c->context);
  }
}

void
idle_init(void)
{
  for (int i = 0; i < NCPU; i++) {
    struct proc *p = &idle[i];
    initlock(&p->lock, "idle");
    p->policy = SCHED_IDLE;
    p->pid = -1 - i;
    p->cpu = i;
    p->prio = -1;
    p->state = SLEEPING;
    snprintf(p->name, sizeof(p->name), "idle/%d", i);
    p->context.ra = (uint64)idle_loop;
    p->context.sp = (uint64)&stacks[i][PGSIZE];
  }
}

static struct proc *
idle_pick(struct class_rq *q, int cpu)
{
  return &idle[cpu];
}

void
idle_run(struct proc *p)
{
  // c->proc stays null. Interrupts run on the scheduler stack and do not
  // charge idle time to a user process or try to yield an idle descriptor.
  acquire(&p->lock);
  p->switches++;
  p->started = r_time();
  p->state = RUNNING;
  release(&p->lock);
  swtch(&mycpu()->context, &p->context);
  acquire(&p->lock);
  sched_charge(p, r_time());
  p->state = SLEEPING;
  release(&p->lock);
}

struct proc *
idle_at(int i)
{
  return &idle[i];
}

const struct sched_class idle_sched_class = {
  .policy = SCHED_IDLE,
  .pick = idle_pick,
};
