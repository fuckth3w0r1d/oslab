#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/schedinfo.h"
#include "user/user.h"

#define UNIT ((uint64)SCHED_TICK / 1000)

// Take the snapshot before printing. It does not fit on xv6's user stack.
static struct schedinfo rows[NPROC + NCPU];

static const char *
policy_name(int policy)
{
  switch (policy) {
  case SCHED_MLFQ: return "MLFQ";
  case SCHED_RT:   return "RT";
  case SCHED_FAIR: return "FAIR";
  case SCHED_IDLE: return "IDLE";
  default:         return "?";
  }
}

int
main(int argc, char **argv)
{
  // Only this short-lived viewer changes policy. The shell is unaffected.
  if (argc != 1) {
    if (argc != 3 || !argv[2][0] || strlen(argv[2]) > 4)
      goto usage;
    int kind = !strcmp(argv[1], "rt") ? SCHED_RT :
               !strcmp(argv[1], "fair") ? SCHED_FAIR : -1;
    for (char *p = argv[2]; *p; p++)
      if (*p < '0' || *p > '9')
        goto usage;
    if (kind < 0 || setsched(kind, atoi(argv[2])) < 0)
      goto usage;
  }
  static const char *states[] = {"free", "new", "sleep", "ready", "run", "exit"};
  int n = schedlist(rows, NPROC + NCPU);
  if (n < 0) {
    fprintf(2, "schedstat: cannot read scheduler data\n");
    exit(1);
  }

  // One nominal timer tick is 1,000,000 timebase counts.
  printf("Times in 1/1000 tick. PICKS counts dispatches.\n");
  printf("PID\tCPU\tSTATE\tCLASS\tPRI\tWEIGHT\tRUN\tVRUN\tWAIT\tPICKS\tNAME\n");
  for (int i = 0; i < n; i++) {
    struct schedinfo *s = &rows[i];
    const char *state = (uint)s->state < sizeof(states) / sizeof(states[0])
                          ? states[s->state] : "?";
    printf("%d\t%d\t%s\t%s\t", s->pid, s->cpu, state, policy_name(s->policy));
    if (s->policy == SCHED_MLFQ || s->policy == SCHED_RT)
      printf("%d\t-\t", s->prio);
    else if (s->policy == SCHED_FAIR)
      printf("-\t%d\t", s->weight);
    else
      printf("-\t-\t");
    printf("%lu\t", s->runtime / UNIT);
    if (s->policy == SCHED_FAIR)
      printf("%lu\t", s->vruntime / UNIT);
    else
      printf("-\t");
    s->name[sizeof(s->name) - 1] = 0;
    printf("%lu\t%lu\t%s\n", s->waittime / UNIT, s->switches, s->name);
  }
  exit(0);
usage:
  fprintf(2, "usage: schedstat [rt 0..3 | fair 128..4096] (options require CLASS)\n");
  exit(1);
}
