#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "schedinfo.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

#if XV6_MLFQ
static const int quantum[NQUEUE] = {1, 2, 4, 8};

struct runqueue {
  struct spinlock lock;
  struct proc *head[NQUEUE];
  struct proc *tail[NQUEUE];
  int nr_running;
  uint64 enqueues;
  uint64 dequeues;
  uint64 steals;
};

static struct runqueue runqueues[NCPU];
static uint boost_generation;
static char *rq_names[NCPU] = {
  "rq0", "rq1", "rq2", "rq3", "rq4", "rq5", "rq6", "rq7"
};

#endif

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

#if XV6_MLFQ
// Append a RUNNABLE process to a CPU's queue. The caller holds p->lock.
static void
rq_push(struct proc *p, int cpu)
{
  if(!holding(&p->lock))
    panic("rq_push p");
  if(p->state != RUNNABLE || p->on_rq)
    panic("rq_push state");

  uint generation = __atomic_load_n(&boost_generation, __ATOMIC_ACQUIRE);
  if(p->boost_seen != generation){
    p->priority = 0;
    p->slice_ticks = 0;
    p->boost_seen = generation;
  }

#ifdef LAB_LOCK
  if(p->pinned_cpu >= 0)
    cpu = p->pinned_cpu;
#endif
  if(cpu < 0 || cpu >= NCPU)
    cpu = 0;

  struct runqueue *rq = &runqueues[cpu];
  acquire(&rq->lock);
  int level = p->priority;
  if(level < 0 || level >= NQUEUE)
    panic("rq_push priority");
  p->rq_next = 0;
  if(rq->tail[level])
    rq->tail[level]->rq_next = p;
  else
    rq->head[level] = p;
  rq->tail[level] = p;
  p->on_rq = 1;
  p->last_cpu = cpu;
  rq->nr_running++;
  rq->enqueues++;
  release(&rq->lock);
}

// Remove the highest-priority process from a CPU's local queue.
static struct proc*
rq_pop_local(int cpu)
{
  struct runqueue *rq = &runqueues[cpu];
  struct proc *p = 0;

  acquire(&rq->lock);
  for(int level = 0; level < NQUEUE; level++){
    if((p = rq->head[level]) == 0)
      continue;
    rq->head[level] = p->rq_next;
    if(rq->head[level] == 0)
      rq->tail[level] = 0;
    p->rq_next = 0;
    p->on_rq = 0;
    rq->nr_running--;
    rq->dequeues++;
    break;
  }
  release(&rq->lock);
  return p;
}

// Steal one unpinned process from the tail of another CPU's lowest queue.
// The returned process is not placed on the local queue; the caller runs it.
static struct proc*
rq_steal(int dst_cpu)
{
  for(int off = 1; off < NCPU; off++){
    int victim = (dst_cpu + off) % NCPU;
    struct runqueue *rq = &runqueues[victim];
    acquire(&rq->lock);
    for(int level = NQUEUE - 1; level >= 0; level--){
      struct proc *prev = 0;
      struct proc *cur = rq->head[level];
      struct proc *candidate = 0;
      struct proc *candidate_prev = 0;
      while(cur){
        int pinned = 0;
#ifdef LAB_LOCK
        pinned = cur->pinned_cpu >= 0;
#endif
        if(!pinned){
          candidate = cur;
          candidate_prev = prev;
        }
        prev = cur;
        cur = cur->rq_next;
      }
      if(candidate){
        if(candidate_prev)
          candidate_prev->rq_next = candidate->rq_next;
        else
          rq->head[level] = candidate->rq_next;
        if(rq->tail[level] == candidate)
          rq->tail[level] = candidate_prev;
        candidate->rq_next = 0;
        candidate->on_rq = 0;
        candidate->last_cpu = dst_cpu;
        rq->nr_running--;
        rq->dequeues++;
        release(&rq->lock);
        __sync_fetch_and_add(&runqueues[dst_cpu].steals, 1);
        return candidate;
      }
    }
    release(&rq->lock);
  }
  return 0;
}

static int
rq_has_higher(int cpu, int priority)
{
  if(priority <= 0)
    return 0;
  int found = 0;
  struct runqueue *rq = &runqueues[cpu];
  acquire(&rq->lock);
  for(int level = 0; level < priority; level++){
    if(rq->head[level]){
      found = 1;
      break;
    }
  }
  release(&rq->lock);
  return found;
}

void
scheduler_boost(void)
{
  uint generation = __atomic_add_fetch(&boost_generation, 1,
                                        __ATOMIC_ACQ_REL);

  for(int cpu = 0; cpu < NCPU; cpu++){
    struct runqueue *rq = &runqueues[cpu];
    acquire(&rq->lock);
    for(int level = 0; level < NQUEUE; level++){
      for(struct proc *p = rq->head[level]; p; p = p->rq_next){
        p->priority = 0;
        p->slice_ticks = 0;
        p->boost_seen = generation;
      }
      if(level == 0 || rq->head[level] == 0)
        continue;
      if(rq->tail[0])
        rq->tail[0]->rq_next = rq->head[level];
      else
        rq->head[0] = rq->head[level];
      rq->tail[0] = rq->tail[level];
      rq->head[level] = 0;
      rq->tail[level] = 0;
    }
    release(&rq->lock);
  }
}

#else
static void
rq_push(struct proc *p, int cpu)
{
  class_enqueue(p);
}
#endif

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
#if XV6_MLFQ
  for(int i = 0; i < NCPU; i++)
    initlock(&runqueues[i].lock, rq_names[i]);
#else
  class_init();
#endif
  for(p = proc; p < &proc[NPROC]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;
  
  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;
#ifdef LAB_LOCK
  p->pinned_cpu = -1;
#endif
  p->priority = 0;
  p->slice_ticks = 0;
  p->last_cpu = cpuid();
  p->on_rq = 0;
#if XV6_MLFQ
  p->boost_seen = __atomic_load_n(&boost_generation, __ATOMIC_ACQUIRE);
#else
  p->policy = SCHED_FAIR;
  p->vruntime = 0;
#endif
  p->run_ticks = 0;
  p->dispatches = 0;
  p->rq_next = 0;
  p->trace_mask = 0;
  p->sandbox_mask = 0;
  p->sandbox_path[0] = 0;
  p->sandbox_set = 0;
  p->denied = 0;
  p->restrictions = 0;
  p->protected_ip = 0;
  p->alarm_interval = 0;
  p->alarm_elapsed = 0;
  p->alarm_handler = 0;
  p->alarm_active = 0;
  memset(&p->alarm_saved, 0, sizeof(p->alarm_saved));
  memset(p->vmas, 0, sizeof(p->vmas));
  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  p->usyscall = (struct usyscall *)kalloc();
  if(p->usyscall == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  memset(p->usyscall, 0, PGSIZE);
  p->usyscall->pid = p->pid;

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->on_rq)
    panic("freeproc on rq");
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;
  if(p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  if(p->usyscall)
    kfree(p->usyscall);
  p->usyscall = 0;
  p->sz = 0;
  p->pid = 0;
  p->parent = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
  p->alarm_interval = 0;
  p->alarm_elapsed = 0;
  p->alarm_handler = 0;
  p->alarm_active = 0;
  p->priority = 0;
  p->slice_ticks = 0;
  p->last_cpu = 0;
  p->boost_seen = 0;
  p->run_ticks = 0;
  p->dispatches = 0;
  p->rq_next = 0;
  memset(&p->alarm_saved, 0, sizeof(p->alarm_saved));
  memset(p->vmas, 0, sizeof(p->vmas));
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  // Expose only this process's PID, with no user write permission.
  if(mappages(pagetable, USYSCALL, PGSIZE, (uint64)p->usyscall, PTE_R | PTE_U) < 0){
    uvmunmap(pagetable, TRAPFRAME, 1, 0);
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }
  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmunmap(pagetable, USYSCALL, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = namei("/");

  p->state = RUNNABLE;
  rq_push(p, 0);

  release(&p->lock);
}

// Grow or shrink user memory by n bytes (eager sbrk).
// allow_super selects whether 2 MiB-aligned ranges may use superpages.
// Return 0 on success, -1 on failure.
int
growproc(int n, int allow_super)
{
  uint64 sz;
  struct proc *p = myproc();
  int flags = allow_super ? UVM_SUPER : 0;
#if XV6_ATTACK
  // Syscall lab "Attack xv6": sbrk memory is handed out unscrubbed.
  flags |= UVM_NOZERO;
#endif

  sz = p->sz;
  if(n > 0){
    if((sz = uvmallocmode(p->pagetable, sz, sz + n, PTE_W, flags)) == 0) {
      return -1;
    }
  } else if(n < 0){
    // Preserve xv6's behavior: shrinking below zero leaves the break alone.
    if((uint64)(-(long)n) > sz)
      return 0;
    uint64 target = sz + n;
    sz = uvmdealloc(p->pagetable, sz, target);
    if(sz != target)
      return -1;
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy user memory from parent to child.
  if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;
  // Inherit memory-mapped file VMAs (MAP_PRIVATE via COW, MAP_SHARED direct).
  if(vma_fork(p, np) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);
  np->trace_mask = p->trace_mask;
  np->sandbox_mask = p->sandbox_mask;
  np->sandbox_set = p->sandbox_set;
  safestrcpy(np->sandbox_path,p->sandbox_path,sizeof(np->sandbox_path));
  

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for(i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);
  np->denied = p->denied;
  np->restrictions = p->restrictions;
  if(p->protected_ip)
    np->protected_ip = idup(p->protected_ip);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  rq_push(np, np->last_cpu);
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC]; pp++){
    if(pp->parent == p){
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if(p == initproc)
    panic("init exiting");
  
  // Write back dirty MAP_SHARED pages, unmap VMA PTEs, and release file refs.
  netexit(p->pid);
  vma_exit(p);
  // Close all open files.
  for(int fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd]){
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  if(p->protected_ip){
    iput(p->protected_ip);
    p->protected_ip = 0;
  }
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);
  
  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++){
      if(pp->parent == p){
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if(pp->state == ZOMBIE){
          // Found one.
          pid = pp->pid;
          if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                  sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    // Wait for a child to exit.
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct cpu *c = mycpu();
  int id = cpuid();

  c->proc = 0;
  for(;;){
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

#if XV6_MLFQ
    struct proc *p = rq_pop_local(id);
    if(p == 0)
      p = rq_steal(id);
    if(!p)
      asm volatile("wfi");
#else
    struct proc *p = class_pick(id);
#endif
    if(!p)
      continue;

    acquire(&p->lock);
    if(p->state != RUNNABLE || p->on_rq)
      panic("scheduler state");
    p->state = RUNNING;
    p->last_cpu = id;
    p->dispatches++;
    c->proc = p;
    swtch(&c->context, &p->context);

    // sched() returns here with p->lock held. Only now is it safe to
    // publish a yielding process to another CPU's runqueue.
    c->proc = 0;
    if(p->state == RUNNABLE)
      rq_push(p, p->last_cpu);
    release(&p->lock);
  }
}

#if XV6_MLFQ
int
scheduler_tick(void)
{
  struct proc *p = myproc();
  if(p == 0)
    return 0;

  uint generation = __atomic_load_n(&boost_generation, __ATOMIC_ACQUIRE);
  if(p->boost_seen != generation){
    p->priority = 0;
    p->slice_ticks = 0;
    p->boost_seen = generation;
  }

  p->run_ticks++;
  p->slice_ticks++;
  if(p->slice_ticks >= quantum[p->priority]){
    p->slice_ticks = 0;
    // init must keep draining orphaned children during fork-heavy workloads.
    if(p != initproc && p->priority < NQUEUE - 1)
      p->priority++;
    return 1;
  }
  return rq_has_higher(cpuid(), p->priority);
}

int
proc_setpriority(int priority)
{
  if(priority < 0 || priority >= NQUEUE)
    return -1;
  struct proc *p = myproc();
  p->priority = priority;
  p->slice_ticks = 0;
  p->boost_seen = __atomic_load_n(&boost_generation, __ATOMIC_ACQUIRE);
  yield();
  return 0;
}

#else
int
proc_setpriority(int priority)
{
  return proc_setscheduler(myproc()->policy, priority);
}
#endif

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock))
    panic("sched p->lock");
  if(mycpu()->noff != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched RUNNING");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Sleep on channel chan, releasing condition lock lk.
// Re-acquires lk when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  // Must acquire p->lock in order to
  // change p->state and then call sched.
  // Once we hold p->lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup locks p->lock),
  // so it's okay to release lk.

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  // Go to sleep.
  p->chan = chan;
  p->slice_ticks = 0;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on channel chan.
// Caller should hold the condition lock.
void
wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
        // Run the reaper where the event was generated. This avoids
        // waiting for a timer on its previous, possibly idle, CPU.
        rq_push(p, p == initproc ? cpuid() : p->last_cpu);
      }
      release(&p->lock);
    }
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
      p->killed = 1;
      if(p->state == SLEEPING){
        // Wake process from sleep().
        p->state = RUNNABLE;
        rq_push(p, p->last_cpu);
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->pid, state, p->name);
    printf("\n");
  }
}

uint64
nproc(void)
{
  uint64 count = 0;
  struct proc *p;
  for(p = proc;p<&proc[NPROC];p++){
    acquire(&p->lock);
    if(p->state != UNUSED)
      count++;
    release(&p->lock);
  }
  return count;
}
