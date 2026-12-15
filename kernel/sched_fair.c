#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

// Keep a common lower bound for new and waking tasks, including when a
// process migrates. A sleeping process cannot accumulate unlimited credit.
void
fair_update_min(struct class_rq *q, uint64 fallback)
{
  uint64 min = q->fair ? q->fair->vruntime : (uint64)-1;
  for (int i = 0; i < NCPU; i++) {
    struct proc *r = q->running[i];
    if (r && r->policy == SCHED_FAIR && r->vruntime < min)
      min = r->vruntime;
  }
  if (min == (uint64)-1)
    min = fallback;
  if (min > q->min_vruntime)
    q->min_vruntime = min;
}

static void
fair_enqueue(struct class_rq *q, struct proc *p)
{
  if (p->vruntime < q->min_vruntime)
    p->vruntime = q->min_vruntime;
  // NPROC is small. A sorted list needs no allocation; ties stay FIFO.
  struct proc **link = &q->fair;
  while (*link && (*link)->vruntime <= p->vruntime)
    link = &(*link)->qnext;
  p->qnext = *link;
  *link = p;
}

static struct proc *
fair_pick(struct class_rq *q, int cpu)
{
  struct proc *p = q->fair;
  if (p)
    q->fair = p->qnext;
  return p;
}

static int
fair_tick(struct class_rq *q, struct proc *p)
{
  // Re-evaluate the leftmost task once per tick when there is competition.
  return q->fair != 0 && p->vruntime >= q->fair->vruntime;
}

const struct sched_class fair_sched_class = {
  .policy = SCHED_FAIR,
  .enqueue = fair_enqueue,
  .pick = fair_pick,
  .tick = fair_tick,
};
