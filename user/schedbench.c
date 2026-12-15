#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/schedinfo.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

#define WORKERS 3
#define UNIT ((uint64)SCHED_TICK / 1000)

struct sample {
  int id;
  uint64 run;
  uint64 wait;
  uint64 picks;
};

// Reads can return a short count when several workers use the same pipe.
static int
readall(int fd, void *buf, int size)
{
  char *p = buf;
  while (size > 0) {
    int n = read(fd, p, size);
    if (n <= 0)
      return -1;
    p += n;
    size -= n;
  }
  return 0;
}

static void
worker(int id, int fair, int weight, uint duration, int ready, int gate, int output)
{
  struct schedinfo before, after;
  uint start;
  if (fair && setsched(SCHED_FAIR, weight) < 0)
    exit(1);
  if (getsched(0, &before) < 0 || write(ready, "r", 1) != 1)
    exit(1);
  close(ready);
  if (readall(gate, &start, sizeof(start)) < 0)
    exit(1);

  // All workers use one wall-clock deadline, including those dispatched late.
  // Batch CPU work to avoid turning the benchmark into a syscall throughput test.
  while ((uint)uptime() - start < duration)
    for (int i = 0; i < 4096; i++)
      asm volatile("nop");

  if (getsched(0, &after) < 0)
    exit(1);
  struct sample s = {id, after.runtime - before.runtime,
                     after.waittime - before.waittime,
                     after.switches - before.switches};
  exit(write(output, &s, sizeof(s)) == sizeof(s) ? 0 : 1);
}

static int
measure(int fair, int weighted, int duration)
{
  int ready[2], gate[2], output[2];
  int weights[WORKERS] = {SCHED_WEIGHT, SCHED_WEIGHT,
                          weighted ? 2 * SCHED_WEIGHT : SCHED_WEIGHT};
  struct sample results[WORKERS] = {0};
  char signals[WORKERS];
  uint start[WORKERS];

  if (pipe(ready) < 0 || pipe(gate) < 0 || pipe(output) < 0)
    return -1;
  int created = 0;
  for (; created < WORKERS; created++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      close(ready[0]);
      close(gate[1]);
      close(output[0]);
      worker(created, fair, weights[created], duration, ready[1], gate[0], output[1]);
    }
  }
  close(ready[1]);
  close(gate[0]);
  close(output[1]);

  // Align the beginning with a tick. Waiting for the gate is blocked time,
  // which is excluded from the kernel's runnable wait and runtime counters.
  int ok = created == WORKERS && readall(ready[0], signals, sizeof(signals)) == 0;
  close(ready[0]);
  if (ok) {
    pause(1);
    start[0] = uptime();
    for (int i = 1; i < WORKERS; i++)
      start[i] = start[0];
    ok = write(gate[1], start, sizeof(start)) == sizeof(start);
  }
  close(gate[1]);
  // Collect by worker ID, regardless of completion order.
  for (int i = 0; ok && i < WORKERS; i++) {
    struct sample row;
    ok = readall(output[0], &row, sizeof(row)) == 0 && (uint)row.id < WORKERS;
    if (ok)
      results[row.id] = row;
  }
  close(output[0]);
  for (int i = 0; i < created; i++) {
    int status;
    if (wait(&status) < 0 || status != 0)
      ok = 0;
  }
  if (!ok)
    return -1;

  uint64 total = 0, picks = 0;
  for (int i = 0; i < WORKERS; i++) {
    if (!results[i].run)
      return -1;
    total += results[i].run;
    picks += results[i].picks;
  }
  if (fair)
    printf("%s (%d ticks)\n", weighted ? "weighted 1:1:2" : "equal 1:1:1", duration);
  else
    printf("default run %d (%d ticks)\n", weighted + 1, duration);
  printf("TASK\tWEIGHT\tRUN\tWAIT\tPICKS\tSHARE\n");
  for (int i = 0; i < WORKERS; i++) {
    struct sample *s = &results[i];
    uint pct = (s->run * 1000 + total / 2) / total;
    printf("%c\t", 'A' + i);
    if (fair)
      printf("%d\t", weights[i]);
    else
      printf("-\t");
    printf("%lu\t%lu\t%lu\t%u.%u%%\n", s->run / UNIT, s->wait / UNIT,
           s->picks, pct / 10, pct % 10);
  }
  printf("worker picks = %lu\n", picks);
  return 0;
}

// With one core and one low-priority CPU-bound worker, a blocked controller
// should regain the CPU when the next tick wakes it. waittime counts only
// the time spent runnable, excluding the controller's sleep and syscall work.
static int
wake_latency(void)
{
  struct sysinfo sys;
  struct schedinfo self, first, last, before, after;
  int ready[2];
  char byte;
  if (sysinfo(&sys) < 0 || sys.cpus != 1 || getsched(0, &self) < 0) {
    fprintf(2, "schedbench wake: use CPUS=1\n");
    return 1;
  }
  int mlfq = self.policy == SCHED_MLFQ;
  if ((mlfq ? setpriority(0) : setsched(SCHED_RT, 0)) < 0 || pipe(ready) < 0)
    return 1;
  int pid = fork();
  if (pid < 0)
    return 1;
  if (!pid) {
    close(ready[0]);
    if ((mlfq ? setpriority(3) : setsched(SCHED_RT, 3)) < 0 ||
        write(ready[1], "r", 1) != 1)
      exit(1);
    uint start = uptime();
    while ((uint)uptime() - start < 80)
      for (int i = 0; i < 4096; i++)
        asm volatile("nop");
    exit(0);
  }
  close(ready[1]);
  int ok = read(ready[0], &byte, 1) == 1 && getsched(pid, &first) == 0;
  close(ready[0]);
  uint64 sum = 0, max = 0;
  int n = 0;
  for (int i = 0; ok && i < 16 && n < 8; i++) {
    ok = getsched(0, &before) == 0 && pause(1) == 0 && getsched(0, &after) == 0;
    if (!ok || after.switches != before.switches + 1)
      continue;
    uint64 wait = after.waittime - before.waittime;
    sum += wait;
    if (wait > max)
      max = wait;
    n++;
  }
  ok = ok && n == 8 && getsched(pid, &last) == 0 && last.state != 5 &&
       last.runtime > first.runtime;
  kill(pid);
  if (wait(0) != pid || !ok) {
    fprintf(2, "schedbench wake: incomplete sample\n");
    return 1;
  }
  printf("schedbench wake: %s, samples=%d, mean=%lu, max=%lu timebase counts\n",
         mlfq ? "MLFQ" : "CLASS", n, sum / n, max);
  return 0;
}

int
main(int argc, char **argv)
{
  if (argc == 2 && !strcmp(argv[1], "wake"))
    exit(wake_latency());
  int duration = 60;
  struct sysinfo sys;
  struct schedinfo self;
  if (argc == 2 && strlen(argv[1]) <= 4) {
    for (char *s = argv[1]; *s; s++)
      if (*s < '0' || *s > '9')
        goto usage;
    duration = atoi(argv[1]);
  } else if (argc != 1) {
    goto usage;
  }
  if (duration < 12 || duration > 1200)
    goto usage;
  if (sysinfo(&sys) < 0 || getsched(0, &self) < 0) {
    fprintf(2, "schedbench: cannot read scheduler data\n");
    exit(1);
  }
  int fair = self.policy != SCHED_MLFQ;
  printf("schedbench: %s, cpus=%lu, RUN/WAIT in 1/1000 tick\n",
         fair ? "CLASS" : "MLFQ", sys.cpus);
  if (!fair)
    printf("MLFQ has no weights. Both runs use its default policy.\n");
  if (sys.cpus != 1)
    printf("Use CPUS=1 for competing workers. On SMP they may run in parallel.\n");
  if (measure(fair, 0, duration) < 0 || measure(fair, 1, duration) < 0) {
    fprintf(2, "schedbench: incomplete sample\n");
    exit(1);
  }
  printf("schedbench: done\n");
  exit(0);

usage:
  fprintf(2, "usage: schedbench [wake | ticks per run, 12..1200]\n");
  exit(1);
}
