#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

// Lower numbers win. A FIFO per priority gives round-robin service to
// equal-priority threads; the priority never decays as in MLFQ.
static void
rt_enqueue(struct class_rq *q, struct proc *p)
{
  int i = p->prio;
  p->qnext = 0;
  if (q->rt_tail[i])
    q->rt_tail[i]->qnext = p;
  else
    q->rt_head[i] = p;
  q->rt_tail[i] = p;

  // Do not wait for a lower-priority task to exhaust its slice. Remote
  // harts consume the request at a safe trap boundary (no reschedule IPI).
  for (int cpu = 0; cpu < NCPU; cpu++) {
    struct proc *r = q->running[cpu];
    if (r && (r->policy != SCHED_RT || r->prio > i))
      sched_request(cpu);
  }
}

static struct proc *
rt_pick(struct class_rq *q, int cpu)
{
  for (int i = 0; i < NPRIO; i++) {
    struct proc *p = q->rt_head[i];
    if (p) {
      q->rt_head[i] = p->qnext;
      if (!q->rt_head[i])
        q->rt_tail[i] = 0;
      return p;
    }
  }
  return 0;
}

static int
rt_tick(struct class_rq *q, struct proc *p)
{
  if (--p->remaining > 0)
    return 0;
  p->remaining = SCHED_RT_SLICE;
  return q->rt_head[p->prio] != 0;
}

const struct sched_class rt_sched_class = {
  .policy = SCHED_RT,
  .enqueue = rt_enqueue,
  .pick = rt_pick,
  .tick = rt_tick,
};
