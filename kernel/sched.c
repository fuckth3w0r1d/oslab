#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

// The short global critical section orders RT work across all harts. Order:
// p->lock -> rq.lock. The picker drops rq.lock before taking p->lock, and
// neither the lock nor a pointer into a queue is held across swtch().
static struct class_rq rq;
static const struct sched_class *const classes[] = {
  &rt_sched_class, &fair_sched_class, &idle_sched_class,
};

static const struct sched_class *
policy(struct proc *p)
{
  for (int i = 0; i < NELEM(classes); i++)
    if (classes[i]->policy == p->policy)
      return classes[i];
  panic("sched policy");
}

void
sched_init(void)
{
  initlock(&rq.lock, "classrq");
  idle_init();
  printk("scheduler: CLASS (RT > FAIR > IDLE)\n");
}

void
sched_new(struct proc *p)
{
  // A fork starts in FAIR, even if its parent was real-time.
  p->policy = SCHED_FAIR;
  p->prio = 0;
  p->weight = SCHED_WEIGHT;
  p->ticks_used = p->remaining = 0;
}

static void
enqueue(struct proc *p)
{
  if (p->onq || p->policy == SCHED_IDLE)
    panic("sched enqueue");
  p->onq = 1;
  p->queued = r_time();
  policy(p)->enqueue(&rq, p);
}

void
sched_ready(struct proc *p)
{
  acquire(&rq.lock);
  enqueue(p);
  release(&rq.lock);
}

struct proc *
sched_pick(int cpu)
{
  struct proc *p = 0;
  acquire(&rq.lock);
  for (int i = 0; i < NELEM(classes) && !p; i++)
    p = classes[i]->pick(&rq, cpu);
  if (p->policy != SCHED_IDLE) {
    p->qnext = 0;
    p->onq = 0;
    rq.running[cpu] = p;
  }
  release(&rq.lock);
  return p;
}

void
sched_block(struct proc *p)
{
  if (p->policy == SCHED_RT)
    p->remaining = SCHED_RT_SLICE;
}

void
sched_finish(struct proc *p)
{
  acquire(&rq.lock);
  sched_charge(p, r_time());
  rq.running[cpuid()] = 0;
  if (p->state == RUNNABLE)
    enqueue(p);
  if (p->policy == SCHED_FAIR)
    fair_update_min(&rq, p->vruntime);
  release(&rq.lock);
}

void
sched_tick(void)
{
  struct proc *p = myproc();
  if (!p)
    return;
  acquire(&p->lock);
  acquire(&rq.lock);
  sched_charge(p, r_time());
  if (p->policy == SCHED_FAIR)
    fair_update_min(&rq, p->vruntime);
  if (policy(p)->tick(&rq, p))
    sched_request(cpuid());
  release(&rq.lock);
  release(&p->lock);
}

// MLFQ aging does not apply to fixed RT priorities or FAIR weights.
void
sched_boost_epoch(void)
{
}

static int
set_current(int kind, int value, int legacy)
{
  struct proc *p = myproc();
  if (kind == SCHED_RT) {
    if (value < 0 || value >= NPRIO)
      return -1;
  } else if (kind != SCHED_FAIR || value < SCHED_MIN_WEIGHT ||
             value > SCHED_MAX_WEIGHT) {
    return -1;
  }
  acquire(&p->lock);
  acquire(&rq.lock);
  // End the previous accounting interval before changing its weight.
  sched_charge(p, r_time());
  int changed = p->policy != kind;
  p->policy = kind;
  p->weight = kind == SCHED_FAIR ? value : 0;
  p->prio = kind == SCHED_RT ? value : legacy;
  if (changed || kind == SCHED_FAIR)
    p->remaining = SCHED_RT_SLICE;
  if (kind == SCHED_FAIR && p->vruntime < rq.min_vruntime)
    p->vruntime = rq.min_vruntime;
  fair_update_min(&rq, p->vruntime);
  release(&rq.lock);
  release(&p->lock);
  // A downgrade may make a waiting task eligible immediately.
  yield();
  return 0;
}

int
sched_set(int kind, int value)
{
  return set_current(kind, value, 0);
}

int
ksetpriority(int level)
{
  // Preserve the task-one interface. Ordinary levels map to FAIR weights,
  // never silently promote a normal process into the real-time class.
  if (level < 0 || level >= NPRIO)
    return -1;
  if (myproc()->policy == SCHED_RT)
    return sched_set(SCHED_RT, level);
  return set_current(SCHED_FAIR, SCHED_WEIGHT >> level, level);
}
