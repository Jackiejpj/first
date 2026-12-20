#include "kernel/types.h"
#include "kernel/schedinfo.h"
#include "user/user.h"

static void
check(int ok, char *msg)
{
  if(!ok){
    printf("classtest: FAIL %s\n", msg);
    exit(1);
  }
}

static struct schedinfo
info(void)
{
  struct schedinfo s;
  check(schedinfo(&s) == 0 && s.last_cpu == 0, "schedinfo or affinity");
  return s;
}

static void
burn(int ticks)
{
  uint64 start = info().run_ticks;
  while(info().run_ticks - start < ticks)
    ;
}

static void
reap(void)
{
  int status;
  check(wait(&status) > 0 && status == 0, "child");
}

// Both workers block before the controller opens the gate. Pinning all
// three to one hart makes their dispatch order observable even on SMP.
static void
compete(int policy)
{
  int ready[2], gate[2], out[2];
  check(pipe(ready) == 0 && pipe(gate) == 0 && pipe(out) == 0, "pipes");
  for(int i = 0; i < 2; i++){
    int pid = fork();
    check(pid >= 0, "fork");
    if(!pid){
      char c = 'A' + i;
      check(cpupin(0) == 0 && setscheduler(policy, 1) == 0, "worker policy");
      write(ready[1], &c, 1);
      char token;
      check(read(gate[0], &token, 1) == 1, "gate");
      write(out[1], &c, 1);
      burn(RT_QUANTUM + 1);
      write(out[1], &c, 1);
      exit(0);
    }
    char c;
    check(read(ready[0], &c, 1) == 1, "ready");
  }
  check(setscheduler(SCHED_RT, 0) == 0, "controller");
  write(gate[1], "go", 2);
  check(setscheduler(SCHED_FAIR, 0) == 0, "restore");
  char order[5] = {0};
  for(int i = 0; i < 4; i++)
    check(read(out[0], order+i, 1) == 1, "order");
  reap();
  reap();
  printf("classtest: %s order %s\n", policy == SCHED_RT ? "RT" : "fair", order);
  check(order[0] != order[1] && order[2] != order[3], "rotation");
  for(int i = 0; i < 2; i++){
    close(ready[i]);
    close(gate[i]);
    close(out[i]);
  }
}

static void
preempt(int policy)
{
  int go[2], out[2];
  check(pipe(go) == 0 && pipe(out) == 0, "preempt pipes");
  check(setscheduler(SCHED_RT, 0) == 0, "high");
  int pid = fork();
  check(pid >= 0, "fork");
  if(!pid){
    check(cpupin(0) == 0 && setscheduler(policy, 3) == 0, "low");
    write(go[1], "g", 1);
    burn(RT_QUANTUM - 1);
    write(out[1], "L", 1);
    exit(0);
  }
  char c;
  check(read(go[0], &c, 1) == 1, "wake");
  write(out[1], "H", 1);
  reap();
  check(read(out[0], &c, 1) == 1 && c == 'H', "RT preemption");
  check(setscheduler(SCHED_FAIR, 0) == 0, "restore");
  for(int i = 0; i < 2; i++){
    close(go[i]);
    close(out[i]);
  }
}

int
main(void)
{
  check(cpupin(0) == 0, "pin");
  check(info().policy == SCHED_FAIR, "default");
  check(setscheduler(SCHED_IDLE, 0) == -1 && setscheduler(SCHED_RT, -1) == -1 &&
        setscheduler(SCHED_FAIR, 4) == -1, "invalid policy or priority");
  check(setpriority(2) == 0, "weight");
  struct schedinfo a = info();
  burn(3);
  struct schedinfo b = info();
  check(b.vruntime - a.vruntime == 4 * (b.run_ticks - a.run_ticks), "vruntime");
  check(setpriority(0) == 0, "reset weight");
  compete(SCHED_FAIR);
  compete(SCHED_RT);
  preempt(SCHED_RT);
  preempt(SCHED_FAIR);
  printf("classtest: RT preemption PASS\n");
  int cpu = 0;
  while(cpupin(cpu) == 0){
    struct schedinfo before, after;
    check(schedinfo(&before) == 0 && before.last_cpu == cpu, "migration");
    pause(4);
    check(schedinfo(&after) == 0 && after.last_cpu == cpu &&
          after.idle_entries > before.idle_entries, "per-CPU idle");
    cpu++;
  }
  printf("classtest: idle on %d CPU(s)\n", cpu);
  printf("classtest: PASS\n");
  exit(0);
}
