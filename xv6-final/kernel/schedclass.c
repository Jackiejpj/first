#include "types.h"
#include "param.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "schedinfo.h"

#if !XV6_MLFQ
// A single FIFO gives all harts the same view of RT ordering. Queued
// scheduling fields are stable until removal. Never take p->lock under rq.
static struct {
  struct spinlock lock;
  struct proc *head, *tail;
  uint64 min_vruntime;
  // Last dispatch snapshot, or UINT64_MAX if not running a fair task.
  uint64 running[NCPU];
} rq;

struct sched_class {
  int policy;
  int (*before)(struct proc *, struct proc *);
  int (*tick)(struct proc *);
  void (*run_idle)(int);
};

static int
rt_before(struct proc *a, struct proc *b)
{
  return a->priority < b->priority;
}

static int
fair_before(struct proc *a, struct proc *b)
{
  return a->vruntime < b->vruntime;
}

static int
eligible(struct proc *p, int cpu)
{
#ifdef LAB_LOCK
  return p->pinned_cpu < 0 || p->pinned_cpu == cpu;
#else
  return 1;
#endif
}

static int
rt_tick(struct proc *p)
{
  if(++p->slice_ticks >= RT_QUANTUM){
    p->slice_ticks = 0;
    return 1;
  }
  for(struct proc *q = rq.head; q; q = q->rq_next)
    if(q->policy == SCHED_RT && eligible(q, cpuid()) && rt_before(q, p))
      return 1;
  return 0;
}

static int
fair_tick(struct proc *p)
{
  // Weights 8:4:2:1. One tick is the minimum scheduling granularity.
  p->vruntime += 1ULL << p->priority;
  uint64 min = p->vruntime;
  for(struct proc *q = rq.head; q; q = q->rq_next)
    if(q->policy == SCHED_FAIR && q->vruntime < min)
      min = q->vruntime;
  rq.running[cpuid()] = p->vruntime;
  for(int i = 0; i < NCPU; i++)
    if(rq.running[i] < min)
      min = rq.running[i];
  if(min > rq.min_vruntime)
    rq.min_vruntime = min;
  return 1;
}

static const struct sched_class rt_sched_class = {
  .policy = SCHED_RT, .before = rt_before, .tick = rt_tick,
};
static const struct sched_class fair_sched_class = {
  .policy = SCHED_FAIR, .before = fair_before, .tick = fair_tick,
};

// Idle tasks use the hart's scheduler stack, never a user process slot.
static struct idle_task {
  const struct sched_class *class;
  uint64 entries;
} idle[NCPU];

static void
idle_run(int cpu)
{
  idle[cpu].entries++;
  asm volatile("wfi");
}

static const struct sched_class idle_sched_class = {
  .policy = SCHED_IDLE, .run_idle = idle_run,
};

void
class_init(void)
{
  initlock(&rq.lock, "sched");
  for(int i = 0; i < NCPU; i++){
    idle[i].class = &idle_sched_class;
    rq.running[i] = ~0ULL;
  }
}

uint64
idle_entries(int cpu)
{
  return idle[cpu].entries;
}

void
class_enqueue(struct proc *p)
{
  if(!holding(&p->lock) || p->state != RUNNABLE || p->on_rq)
    panic("class_enqueue");
  acquire(&rq.lock);
  if(p->policy == SCHED_FAIR && p->vruntime < rq.min_vruntime)
    p->vruntime = rq.min_vruntime;
  p->rq_next = 0;
  if(rq.tail)
    rq.tail->rq_next = p;
  else
    rq.head = p;
  rq.tail = p;
  p->on_rq = 1;
  release(&rq.lock);
}

// Strict comparison preserves FIFO order for ties, including RT peers.
static struct proc *
pick(const struct sched_class *class, int cpu)
{
  struct proc *best = 0, *prev = 0, *before = 0;
  for(struct proc *p = rq.head; p; p = p->rq_next){
    if(p->policy == class->policy && eligible(p, cpu) &&
       (!best || class->before(p, best))){
      best = p;
      before = prev;
    }
    prev = p;
  }
  if(best){
    if(before)
      before->rq_next = best->rq_next;
    else
      rq.head = best->rq_next;
    if(best == rq.tail)
      rq.tail = before;
    best->rq_next = 0;
    best->on_rq = 0;
  }
  return best;
}

struct proc *
class_pick(int cpu)
{
  acquire(&rq.lock);
  struct proc *p = pick(&rt_sched_class, cpu);
  if(!p)
    p = pick(&fair_sched_class, cpu);
  rq.running[cpu] = p && p->policy == SCHED_FAIR ? p->vruntime : ~0ULL;
  release(&rq.lock);
  if(!p)
    idle[cpu].class->run_idle(cpu);
  return p;
}

int
scheduler_tick(void)
{
  struct proc *p = myproc();
  if(!p)
    return 0;
  const struct sched_class *class = p->policy == SCHED_RT ?
    &rt_sched_class : &fair_sched_class;
  acquire(&rq.lock);
  p->run_ticks++;
  int resched = class->tick(p);
  release(&rq.lock);
  return resched;
}

int
proc_setscheduler(int policy, int priority)
{
  if((policy != SCHED_FAIR && policy != SCHED_RT) ||
     priority < 0 || priority >= NQUEUE)
    return -1;
  struct proc *p = myproc();
  push_off();
  p->policy = policy;
  p->priority = priority;
  p->slice_ticks = 0;
  pop_off();
  yield();
  return 0;
}
#endif
