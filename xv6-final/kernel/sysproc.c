#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "sysinfo.h"
#include "schedinfo.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if(t != SBRK_EAGER && t != SBRK_LAZY && t != SBRK_4K)
    return -1;
  if(t != SBRK_LAZY || n < 0) {
    if(growproc(n, t != SBRK_4K) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if(addr + n < addr || addr + n > MMAPBASE)
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;
  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

// trace(mask): print every system call whose bit is set in mask (1 << SYS_x)
// made by this process and its later children, with its return value.
uint64
sys_trace(void)
{
  uint64 mask;
  argaddr(0, &mask);
  myproc()->trace_mask = mask;
  return 0;
}

// sysinfo(&info): fill struct sysinfo with free memory and the number of
// process slots in use, collected by walking kernel data structures.
uint64
sys_sysinfo(void)
{
  uint64 addr;
  struct sysinfo info;
  struct proc *p = myproc();

  argaddr(0,&addr);

  info.freemem = freemem();
  info.nproc = nproc();

  if(copyout(p->pagetable,addr,(char*)&info,sizeof(info))<0)
    return -1;
  
  return 0;
}

// interpose(mask, path): syscall sandbox. Bits set in mask block those
// system calls for this process and its children; open/exec of exactly
// path stay allowed. Repeated calls can only add restrictions: masks are
// OR'ed and a different path clears the exception.
uint64
sys_interpose(void)
{
  uint64 mask;
  char path[MAXPATH];
  struct proc *p = myproc();


  argaddr(0, &mask);
  if(argstr(1, path, sizeof(path)) < 0)
    return -1;

  if(p->sandbox_set == 0) {
    p->sandbox_mask = mask;
    safestrcpy(p->sandbox_path, path, sizeof(p->sandbox_path));
    p->sandbox_set = 1;
  } else {
    p->sandbox_mask |= mask;
    if(strncmp(p->sandbox_path, path, MAXPATH) != 0)
      p->sandbox_path[0] = 0;
  }

  return 0;
}

// sigalarm(ticks, handler): run handler after every ticks timer ticks of
// CPU time (see usertrap). sigalarm(0, 0) turns the alarm off.
uint64
sys_sigalarm(void)
{
  int interval;
  uint64 handler;
  struct proc *p = myproc();

  argint(0,&interval);
  argaddr(1,&handler);
  if(interval < 0)
    return -1;
  p->alarm_interval = interval;
  p->alarm_handler = handler;
  p->alarm_elapsed = 0;
  return 0;

}
// sigreturn(): end an alarm handler, restoring the registers saved when
// the alarm fired (including a0, which is returned unchanged).
uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  if(!p->alarm_active)
    return -1;

  *p->trapframe = p->alarm_saved;
  p->alarm_active = 0;
  p->alarm_elapsed = 0;
  return p->trapframe->a0; 
}

// schedinfo(&info): copy the caller's scheduling policy, last CPU and counters out.
uint64
sys_schedinfo(void)
{
  uint64 addr;
  argaddr(0, &addr);
  struct proc *p = myproc();
  push_off();
  struct schedinfo info = {
#if !XV6_MLFQ
    .policy = p->policy,
    .vruntime = p->vruntime,
    .idle_entries = idle_entries(cpuid()),
#else
    .policy = SCHED_MLFQ,
#endif
    .pid = p->pid,
    .priority = p->priority,
    .last_cpu = p->last_cpu,
    .slice_ticks = p->slice_ticks,
    .run_ticks = p->run_ticks,
    .dispatches = p->dispatches,
  };
  pop_off();
  if(copyout(p->pagetable, addr, (char *)&info, sizeof(info)) < 0)
    return -1;
  return 0;
}

// setpriority(level): change the caller's priority to 0..NQUEUE-1 and yield.
uint64
sys_setpriority(void)
{
  int priority;
  argint(0, &priority);
  return proc_setpriority(priority);
}
#ifdef LAB_LOCK
// cpupin(cpu): limit the caller to one CPU (-1 = unpin).
uint64
sys_cpupin(void)
{
  int id;
  argint(0, &id);
  // -1 unpins. Only harts that actually booted can run
  // pinned tasks; pinning to any other id would strand the process forever.
  if(id < -1 || id >= __atomic_load_n(&ncpu_online, __ATOMIC_ACQUIRE))
    return -1;

  struct proc *p = myproc();
  acquire(&p->lock);
  p->pinned_cpu = id;
  release(&p->lock);

  yield();
  return 0;
}
#endif
// Current process leaf entry. The teaching kernel also shows reserved mappings.
uint64
sys_pgpte(void)
{
  uint64 va;
  argaddr(0, &va);
  if(va >= MAXVA)
    return 0;
  pte_t *pte = pgpte(myproc()->pagetable, va);
  return pte ? *pte : 0;
}

// kpgtbl(): vmprint() the calling process's page table (pgtbl lab).
uint64
sys_kpgtbl(void)
{
  vmprint(myproc()->pagetable);
  return 0;
}

// kptree(): print the kernel page table, showing 2 MiB superpage leaves.
uint64
sys_kptree(void)
{
  extern pagetable_t kernel_pagetable;
  vmprint(kernel_pagetable);
  return 0;
}

// backtrace(): print the kernel call stack of this system call (traps lab).
// The final kernel exposes it as a syscall instead of calling it from
// sys_pause, so that every pause() does not print a backtrace.
uint64
sys_backtrace(void)
{
  backtrace();
  return 0;
}
// pgaccess(va, npages, &mask): report which of npages pages starting at va
// were accessed since the last call (bit i = page i) and clear their A bits.
uint64
sys_pgaccess(void){
  uint64 start;
  uint64 user_mask;
  int npages;
  uint64 mask = 0;
  int cleared = 0;
  pte_t *ptes[64];
  struct proc *p = myproc();

  argaddr(0,&start);
  argint(1,&npages);
  argaddr(2,&user_mask);

  if(npages < 0 || npages >64){
    return -1;
  }
  if(start >= MAXVA)
    return -1;

  uint64 first = PGROUNDDOWN(start);
  if(first + (uint64)npages * PGSIZE > MAXVA)
    return -1;

  for(int i = 0; i < npages;i++){
    uint64 va = first + (uint64)i * PGSIZE;
    pte_t *pte = walk(p->pagetable,va,0);

    if(pte == 0|| (*pte& PTE_V)==0)
      return -1;
    if((*pte&PTE_U)==0 || PTE_LEAF(*pte) == 0)
      return -1;

    ptes[i] = pte;
  }

  for(int i = 0;i < npages;i++){
    if(*ptes[i] & PTE_A)
      mask |= 1ULL << i;
  }

  // Report first: if copyout fails, the access bits are left intact so
  // the information is not lost. copyout may resolve a COW fault (and even
  // split a superpage), so the PTEs are looked up again before clearing.
  if(copyout(p->pagetable,user_mask,(char*)&mask,sizeof(mask)) < 0)
    return -1;

  for(int i = 0;i < npages;i++){
    if((mask & (1ULL << i)) == 0)
      continue;
    pte_t *pte = walk(p->pagetable, first + (uint64)i * PGSIZE, 0);
    if(pte && (*pte & PTE_V) && PTE_LEAF(*pte) && (*pte & PTE_A)){
      *pte &= ~PTE_A;
      cleared = 1;
    }
  }
  if(cleared){
    sfence_vma();
  }

  return 0;
}

uint64
sys_setscheduler(void)
{
#if XV6_MLFQ
  return -1;
#else
  int policy, priority;
  argint(0, &policy);
  argint(1, &priority);
  return proc_setscheduler(policy, priority);
#endif
}
