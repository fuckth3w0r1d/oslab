#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/sysinfo.h"
#include "kernel/schedinfo.h"
#include "user/user.h"

// Run on a quiet machine. One core forces contention; multiple cores exercise
// the same queues under concurrent enqueue, dispatch, wakeup and exit.
#define MAXWORK (2 * NCPU)
static struct schedinfo rows[NPROC + NCPU], before[MAXWORK], after[MAXWORK];
static int pids[MAXWORK], live;
static int failures;

static void
check(char *what, int ok)
{
  printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    failures++;
}

static void
burn(int ticks)
{
  int start = uptime();
  while (uptime() - start < ticks)
    ;
}

// The parent enters RT before fork. Children start in FAIR. Each child
// configures itself, then sends the tick at which it woke the blocked parent.
// All spins have a deadline so even a broken preemptor can return to the test.
static int
workers(int n, int policy, int param, int last_arg, int *stamp)
{
  int fd[2];
  if (pipe(fd) < 0)
    return 0;
  for (int i = 0; i < n; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (!pid) {
      struct schedinfo s;
      close(fd[0]);
      if (getsched(0, &s) < 0 || s.policy != SCHED_FAIR || s.weight != 1024)
        exit(1);
      int arg = i == n - 1 ? last_arg : param;
      if (setsched(policy, arg) < 0)
        exit(1);
      if (n == 1)
        burn(1);
      int t = uptime();
      if (write(fd[1], &t, sizeof(t)) != sizeof(t))
        exit(1);
      close(fd[1]);
      burn(n == 1 ? 26 : 100);
      exit(0);
    }
    pids[live++] = pid;
  }
  close(fd[1]);
  int ok = live == n;
  for (int i = 0; ok && i < n; i++)
    ok = read(fd[0], stamp, sizeof(*stamp)) == sizeof(*stamp);
  close(fd[0]);
  return ok;
}

static void
reap(void)
{
  for (int i = 0; i < live; i++)
    kill(pids[i]);
  for (int i = 0; i < live; i++)
    if (wait(0) < 0)
      check("child cleanup", 0);
  live = 0;
}

static int
sample(struct schedinfo *v)
{
  for (int i = 0; i < live; i++) {
    if (getsched(pids[i], &v[i]) < 0 || v[i].pid != pids[i] ||
        v[i].state == 5) // already a zombie
      return 0;
  }
  return 1;
}

// A lower class/priority must stop running when this RT/0 reader wakes up.
// It must also stay off the CPU across two full RT quanta.
static int
preempt(int policy)
{
  int t;
  int arg = policy == SCHED_RT ? 3 : SCHED_WEIGHT;
  if (!workers(1, policy, arg, arg, &t))
    return 0;
  int delay = uptime() - t;
  if (!sample(before) || before[0].policy != policy)
    return 0;
  burn(4);
  if (!sample(after))
    return 0;
  uint64 extra = after[0].runtime - before[0].runtime;
  printf("  wake delay=%d ticks, lower task ran %lu more time units\n", delay, extra);
  return delay <= 1 && before[0].runtime > 0 && extra == 0 &&
         before[0].switches == after[0].switches;
}

// Both tasks remain CPU-bound. Over 16 ticks at 2 ticks per quantum, each
// should get about 8 ticks in 4 dispatches (allow one boundary dispatch).
static int
roundrobin(void)
{
  int t;
  struct schedinfo a, b;
  if (!workers(1, SCHED_RT, 0, 0, &t) || !sample(before) ||
      before[0].policy != SCHED_RT || before[0].prio != 0 ||
      getsched(0, &a) < 0)
    return 0;
  burn(8 * SCHED_RT_SLICE);
  if (!sample(after) || getsched(0, &b) < 0)
    return 0;
  uint64 me = b.runtime - a.runtime;
  uint64 peer = after[0].runtime - before[0].runtime;
  uint64 turns = after[0].switches - before[0].switches;
  printf("  runtime=%lu/%lu, peer dispatches=%lu\n", me, peer, turns);
  return me && peer && 2 * me <= 3 * peer && 2 * peer <= 3 * me &&
         turns >= 3 && turns <= 5;
}

// The RT controller sleeps during measurement; use actual CPU time, not the
// elapsed lifetime of a child or the number of calls it can make to uptime().
static int
fairshare(int weight)
{
  int t;
  if (!workers(2, SCHED_FAIR, 1024, weight, &t) || pause(4) < 0 ||
      !sample(before) || pause(32) < 0 || !sample(after))
    return 0;
  uint64 a = after[0].runtime - before[0].runtime;
  uint64 b = after[1].runtime - before[1].runtime;
  if (!a || !b)
    return 0;
  int share = 100 * b / (a + b);
  int target = 100 * weight / (1024 + weight);
  printf("  weights=1024/%d, second share=%d%% (target %d%%)\n", weight, share, target);
  return after[0].policy == SCHED_FAIR && after[1].policy == SCHED_FAIR &&
         after[0].weight == 1024 && after[1].weight == weight &&
         share >= target - 6 && share <= target + 6;
}

static int
idle_times(int cpus, uint64 *times)
{
  int count = schedlist(rows, NPROC + NCPU);
  int mask = 0;
  if (count < 0 || count > NPROC + NCPU)
    return 0;
  for (int i = 0; i < count; i++) {
    if (rows[i].policy != SCHED_IDLE)
      continue;
    int cpu = rows[i].cpu;
    if (cpu < 0 || cpu >= cpus || (mask & (1 << cpu)) || rows[i].pid >= 0)
      return 0;
    mask |= 1 << cpu;
    times[cpu] = rows[i].runtime;
  }
  return mask == (1 << cpus) - 1;
}

static int
idle(int cpus)
{
  uint64 a[NCPU], b[NCPU];
  if (!idle_times(cpus, a))
    return 0;
  int start = uptime();
  if (pause(5) < 0 || uptime() - start < 5 || !idle_times(cpus, b))
    return 0;
  for (int i = 0; i < cpus; i++)
    if (b[i] <= a[i])
      return 0;
  return 1;
}

static int
smp(int cpus)
{
  int t, seen = 0, moves = 0;
  if (!workers(2 * cpus, SCHED_FAIR, 1024, 1024, &t) || !sample(before))
    return 0;
  int last[MAXWORK];
  for (int i = 0; i < live; i++)
    last[i] = before[i].cpu;
  for (int tick = 0; tick < 16; tick++) {
    if (pause(1) < 0 || !sample(after))
      return 0;
    for (int i = 0; i < live; i++) {
      int cpu = after[i].cpu;
      if (cpu < 0 || cpu >= cpus)
        return 0;
      seen |= 1 << cpu;
      if (last[i] != cpu)
        moves++;
      last[i] = cpu;
    }
  }
  printf("  workers=%d, CPU mask=0x%x, observed CPU changes=%d\n", live, seen, moves);
  for (int i = 0; i < live; i++)
    if (after[i].runtime <= before[i].runtime ||
        after[i].switches <= before[i].switches)
      return 0;
  return seen == (1 << cpus) - 1;
}

int
main(void)
{
  struct sysinfo info;
  struct schedinfo s;
  if (sysinfo(&info) < 0 || info.cpus < 1 || info.cpus > NCPU ||
      getsched(0, &s) < 0 || s.policy != SCHED_FAIR) {
    printf("classtest: start a CLASS kernel (make qemu SCHED=CLASS)\n");
    exit(1);
  }
  int cpus = info.cpus;
  printf("classtest: %d CPU(s)\n", cpus);
  check("invalid policies and parameters",
        setsched(SCHED_IDLE, 0) < 0 && setsched(SCHED_RT, -1) < 0 &&
        setsched(SCHED_RT, 4) < 0 && setsched(SCHED_FAIR, SCHED_MIN_WEIGHT - 1) < 0 &&
        setsched(SCHED_FAIR, SCHED_MAX_WEIGHT + 1) < 0 && getsched(0, &s) == 0 &&
        s.policy == SCHED_FAIR && s.weight == 1024);
  check("per-CPU idle tasks and timed wakeup", idle(cpus));
  if (setsched(SCHED_RT, 0) < 0) {
    printf("classtest: cannot become RT/0\n");
    exit(1);
  }
  if (cpus == 1) {
    check("RT priority preemption", preempt(SCHED_RT));
    reap();
    check("RT preempts FAIR", preempt(SCHED_FAIR));
    reap();
    check("RT round robin (2 ticks)", roundrobin());
    reap();
    check("FAIR equal weights", fairshare(1024));
    reap();
    check("FAIR weighted 1:2", fairshare(2048));
    reap();
  } else {
    check("multi-core progress and CPU coverage", smp(cpus));
    reap();
  }
  check("return to FAIR", setsched(SCHED_FAIR, 1024) == 0 &&
        getsched(0, &s) == 0 && s.policy == SCHED_FAIR);
  if (failures)
    printf("classtest: %d FAILED\n", failures);
  else
    printf("classtest: ALL PASSED\n");
  exit(failures != 0);
}
