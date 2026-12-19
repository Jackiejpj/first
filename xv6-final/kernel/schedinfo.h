struct schedinfo {
  int pid;
  int priority;
  int last_cpu;
  int slice_ticks;
  uint64 run_ticks;
  uint64 dispatches;
};
