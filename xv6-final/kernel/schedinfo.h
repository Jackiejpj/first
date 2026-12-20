#define SCHED_FAIR 0
#define SCHED_RT 1
#define SCHED_IDLE 2
#define SCHED_MLFQ 3
#define RT_QUANTUM 3

struct schedinfo {
  int policy;
  uint64 vruntime;
  uint64 idle_entries;
  int pid;
  int priority;
  int last_cpu;
  int slice_ticks;
  uint64 run_ticks;
  uint64 dispatches;
};
