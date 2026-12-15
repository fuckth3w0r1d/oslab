#ifndef XV6_SCHEDINFO_H
#define XV6_SCHEDINFO_H

// Shared by user programs and the kernel. Include types.h first.
enum { SCHED_MLFQ, SCHED_RT, SCHED_FAIR, SCHED_IDLE };
#define SCHED_WEIGHT 1024
#define SCHED_MIN_WEIGHT 128
#define SCHED_MAX_WEIGHT 4096
#define SCHED_RT_SLICE 2
#define SCHED_TICK 1000000ULL

// Times use the RISC-V time counter, not wall-clock ticks. Each switch
// counts one dispatch, including reselection of the same process.
struct schedinfo {
  int pid, policy, prio, weight, cpu, state;
  uint64 runtime, vruntime, switches, waittime;
  char name[16];
};
#endif
