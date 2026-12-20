#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/schedinfo.h"
#include "user/user.h"

#define TEST_BOOST_INTERVAL 50

struct result {
  int cpu;
  int priority;
  int latency;
  uint64 run_ticks;
  uint64 dispatches;
};

static void
busy_for(int ticks)
{
  int start = uptime();
  volatile uint64 work = 0;
  while(uptime() - start < ticks)
    for(int i = 0; i < 1000; i++)
      work += i;
  (void)work;
}

static void
read_full(int fd, void *buf, int size)
{
  char *p = buf;
  int total = 0;
  while(total < size){
    int n = read(fd, p + total, size - total);
    if(n <= 0){
      printf("schedtest: short pipe read\n");
      exit(1);
    }
    total += n;
  }
}

static void
read_result(int fd, struct result *r)
{
  read_full(fd, r, sizeof(*r));
}

static void
test_mlfq(void)
{
  int fds[2];
  if(pipe(fds) < 0){
    printf("schedtest: pipe failed\n");
    exit(1);
  }

  // Start just after a boost boundary so this test cannot cross the next one.
  while(uptime() % TEST_BOOST_INTERVAL != 2)
    ;

  int pid = fork();
  if(pid == 0){
    close(fds[0]);
    cpupin(0);
    setpriority(0);
    busy_for(12);
    struct schedinfo s;
    if(schedinfo(&s) < 0)
      exit(1);
    struct result r = {
      .cpu = s.last_cpu,
      .priority = s.priority,
      .run_ticks = s.run_ticks,
      .dispatches = s.dispatches,
    };
    write(fds[1], &r, sizeof(r));
    exit(0);
  }
  if(pid < 0){
    printf("schedtest: fork failed\n");
    exit(1);
  }

  close(fds[1]);
  struct result r;
  read_result(fds[0], &r);
  close(fds[0]);
  wait(0);
  printf("schedtest: mlfq priority=%d run=%ld dispatch=%ld\n",
         r.priority, r.run_ticks, r.dispatches);
  if(r.priority != 3 || r.run_ticks < 7){
    printf("schedtest: FAIL, CPU-bound task was not demoted\n");
    exit(1);
  }
}

static void
test_preemption(void)
{
  int ready[2], go[2], result_pipe[2];
  if(pipe(ready) < 0 || pipe(go) < 0 || pipe(result_pipe) < 0){
    printf("schedtest: preemption pipe failed\n");
    exit(1);
  }

  int high = fork();
  if(high == 0){
    close(ready[0]);
    close(go[1]);
    close(result_pipe[0]);
    cpupin(0);
    write(ready[1], "H", 1);
    int wake_tick;
    if(read(go[0], &wake_tick, sizeof(wake_tick)) != sizeof(wake_tick))
      exit(1);
    struct result r = {.latency = uptime() - wake_tick};
    write(result_pipe[1], &r, sizeof(r));
    exit(0);
  }
  if(high < 0){
    printf("schedtest: high-priority fork failed\n");
    exit(1);
  }

  int low = fork();
  if(low == 0){
    close(ready[0]);
    close(go[0]);
    close(go[1]);
    close(result_pipe[0]);
    cpupin(0);
    setpriority(3);
    write(ready[1], "L", 1);
    busy_for(20);
    exit(0);
  }
  if(low < 0){
    printf("schedtest: low-priority fork failed\n");
    kill(high);
    wait(0);
    exit(1);
  }

  close(ready[1]);
  close(go[0]);
  close(result_pipe[1]);
  char children_ready[2];
  read_full(ready[0], children_ready, sizeof(children_ready));
  int wake_tick = uptime();
  write(go[1], &wake_tick, sizeof(wake_tick));

  struct result r;
  read_result(result_pipe[0], &r);
  kill(low);
  wait(0);
  wait(0);
  printf("schedtest: priority preemption latency=%d tick(s)\n", r.latency);
  if(r.latency > 4){
    printf("schedtest: FAIL, high-priority task was not promptly preemptive\n");
    exit(1);
  }
}

static void
test_work_stealing(int require_multiple_cpus)
{
  int fds[2];
  if(pipe(fds) < 0){
    printf("schedtest: work-stealing pipe failed\n");
    exit(1);
  }

  const int children = 8;
  for(int i = 0; i < children; i++){
    int pid = fork();
    if(pid == 0){
      close(fds[0]);
      busy_for(8);
      struct schedinfo s;
      if(schedinfo(&s) < 0)
        exit(1);
      struct result r = {.cpu = s.last_cpu};
      write(fds[1], &r, sizeof(r));
      exit(0);
    }
    if(pid < 0){
      printf("schedtest: worker fork failed\n");
      exit(1);
    }
  }

  close(fds[1]);
  uint cpu_mask = 0;
  for(int i = 0; i < children; i++){
    struct result r;
    read_result(fds[0], &r);
    if(r.cpu < 0 || r.cpu >= 32){
      printf("schedtest: invalid CPU %d\n", r.cpu);
      exit(1);
    }
    cpu_mask |= 1U << r.cpu;
  }
  close(fds[0]);
  for(int i = 0; i < children; i++)
    wait(0);

  int cpu_count = 0;
  for(uint mask = cpu_mask; mask; mask >>= 1)
    cpu_count += mask & 1;
  printf("schedtest: workers used %d CPU(s), mask=0x%x\n",
         cpu_count, cpu_mask);
  if(require_multiple_cpus && cpu_count < 2){
    printf("schedtest: FAIL, no work stealing observed\n");
    exit(1);
  }
}

int
main(int argc, char **argv)
{
  int single_cpu = argc > 1 && strcmp(argv[1], "single") == 0;
  test_mlfq();
  test_preemption();
  test_work_stealing(!single_cpu);
  printf("schedtest: PASS\n");
  exit(0);
}
