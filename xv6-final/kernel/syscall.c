#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"
#include "sandbox.h"

// Fetch the uint64 at addr from the current process.
int
fetchaddr(uint64 addr, uint64 *ip)
{
  struct proc *p = myproc();
  if(addr >= p->sz || addr+sizeof(uint64) > p->sz) // both tests needed, in case of overflow
    return -1;
  if(copyin(p->pagetable, (char *)ip, addr, sizeof(*ip)) != 0)
    return -1;
  return 0;
}

// Fetch the nul-terminated string at addr from the current process.
// Returns length of string, not including nul, or -1 for error.
int
fetchstr(uint64 addr, char *buf, int max)
{
  struct proc *p = myproc();
  if(copyinstr(p->pagetable, buf, addr, max) < 0)
    return -1;
  return strlen(buf);
}

static uint64
argraw(int n)
{
  struct proc *p = myproc();
  switch (n) {
  case 0:
    return p->trapframe->a0;
  case 1:
    return p->trapframe->a1;
  case 2:
    return p->trapframe->a2;
  case 3:
    return p->trapframe->a3;
  case 4:
    return p->trapframe->a4;
  case 5:
    return p->trapframe->a5;
  }
  panic("argraw");
  return -1;
}

// Fetch the nth 32-bit system call argument.
void
argint(int n, int *ip)
{
  *ip = argraw(n);
}

// Retrieve an argument as a pointer.
// Doesn't check for legality, since
// copyin/copyout will do that.
void
argaddr(int n, uint64 *ip)
{
  *ip = argraw(n);
}

// Fetch the nth word-sized system call argument as a null-terminated string.
// Copies into buf, at most max.
// Returns string length if OK (including nul), -1 if error.
int
argstr(int n, char *buf, int max)
{
  uint64 addr;
  argaddr(n, &addr);
  return fetchstr(addr, buf, max);
}

// Prototypes for the functions that handle system calls.
extern uint64 sys_fork(void);
extern uint64 sys_exit(void);
extern uint64 sys_wait(void);
extern uint64 sys_pipe(void);
extern uint64 sys_read(void);
extern uint64 sys_kill(void);
extern uint64 sys_exec(void);
extern uint64 sys_fstat(void);
extern uint64 sys_chdir(void);
extern uint64 sys_dup(void);
extern uint64 sys_getpid(void);
extern uint64 sys_sbrk(void);
extern uint64 sys_pause(void);
extern uint64 sys_uptime(void);
extern uint64 sys_open(void);
extern uint64 sys_write(void);
extern uint64 sys_mknod(void);
extern uint64 sys_unlink(void);
extern uint64 sys_link(void);
extern uint64 sys_mkdir(void);
extern uint64 sys_close(void);
extern uint64 sys_trace(void);
extern uint64 sys_sysinfo(void);
extern uint64 sys_interpose(void);
extern uint64 sys_sbaudit(void);
extern uint64 sys_sbpolicy(void);
extern uint64 sys_sigalarm(void);
extern uint64 sys_sigreturn(void);
extern uint64 sys_schedinfo(void);
extern uint64 sys_setpriority(void);
extern uint64 sys_setscheduler(void);
#ifdef LAB_LOCK
extern uint64 sys_cpupin(void);
extern uint64 sys_rwlktest(void);
#endif
extern uint64 sys_symlink(void);
extern uint64 sys_pgpte(void);
extern uint64 sys_kpgtbl(void);
extern uint64 sys_pgaccess(void);
extern uint64 sys_kptree(void);
extern uint64 sys_backtrace(void);
extern uint64 sys_mmap(void);
extern uint64 sys_bind(void);
extern uint64 sys_unbind(void);
extern uint64 sys_send(void);
extern uint64 sys_recv(void);
extern uint64 sys_munmap(void);
// An array mapping syscall numbers from syscall.h
// to the function that handles the system call.
static uint64 (*syscalls[])(void) = {
[SYS_fork]    sys_fork,
[SYS_exit]    sys_exit,
[SYS_wait]    sys_wait,
[SYS_pipe]    sys_pipe,
[SYS_read]    sys_read,
[SYS_kill]    sys_kill,
[SYS_exec]    sys_exec,
[SYS_fstat]   sys_fstat,
[SYS_chdir]   sys_chdir,
[SYS_dup]     sys_dup,
[SYS_getpid]  sys_getpid,
[SYS_sbrk]    sys_sbrk,
[SYS_pause]   sys_pause,
[SYS_uptime]  sys_uptime,
[SYS_open]    sys_open,
[SYS_write]   sys_write,
[SYS_mknod]   sys_mknod,
[SYS_unlink]  sys_unlink,
[SYS_link]    sys_link,
[SYS_mkdir]   sys_mkdir,
[SYS_close]   sys_close,
[SYS_trace]   sys_trace,
[SYS_sysinfo] sys_sysinfo,
[SYS_interpose] sys_interpose,
[SYS_sbaudit] sys_sbaudit,
[SYS_sbpolicy] sys_sbpolicy,
[SYS_sigalarm] sys_sigalarm,
[SYS_sigreturn] sys_sigreturn,
[SYS_schedinfo] sys_schedinfo,
[SYS_setpriority] sys_setpriority,
[SYS_setscheduler] sys_setscheduler,
[SYS_symlink] sys_symlink,
[SYS_pgpte] sys_pgpte,
[SYS_kpgtbl] sys_kpgtbl,
[SYS_pgaccess] sys_pgaccess,
[SYS_kptree] sys_kptree,
[SYS_backtrace] sys_backtrace,
#ifdef LAB_LOCK
[SYS_cpupin]   sys_cpupin,
[SYS_rwlktest] sys_rwlktest,
#endif
[SYS_mmap]    sys_mmap,
[SYS_bind] sys_bind,
[SYS_unbind] sys_unbind,
[SYS_send] sys_send,
[SYS_recv] sys_recv,
[SYS_munmap]  sys_munmap,

};

static char *syscall_names[] = {
  [SYS_fork]    = "fork",
  [SYS_exit]    = "exit",
  [SYS_wait]    = "wait",
  [SYS_pipe]    = "pipe",
  [SYS_read]    = "read",
  [SYS_kill]    = "kill",
  [SYS_exec]    = "exec",
  [SYS_fstat]   = "fstat",
  [SYS_chdir]   = "chdir",
  [SYS_dup]     = "dup",
  [SYS_getpid]  = "getpid",
  [SYS_sbrk]    = "sbrk",
  [SYS_pause]   = "pause",
  [SYS_uptime]  = "uptime",
  [SYS_open]    = "open",
  [SYS_write]   = "write",
  [SYS_mknod]   = "mknod",
  [SYS_unlink]  = "unlink",
  [SYS_link]    = "link",
  [SYS_mkdir]   = "mkdir",
  [SYS_close]   = "close",
  [SYS_trace]   = "trace",
  [SYS_sysinfo] = "sysinfo",
  [SYS_interpose] = "interpose",
  [SYS_sbaudit] = "sbaudit",
  [SYS_sbpolicy] = "sbpolicy",
  [SYS_sigalarm] = "sigalarm",
  [SYS_sigreturn] = "sigreturn",
  [SYS_schedinfo] = "schedinfo",
  [SYS_setpriority] = "setpriority",
  [SYS_setscheduler] = "setscheduler",
  [SYS_symlink] = "symlink",
  [SYS_pgpte] = "pgpte",
  [SYS_kpgtbl] = "kpgtbl",
  [SYS_pgaccess] = "pgaccess",
  [SYS_kptree] = "kptree",
  [SYS_backtrace] = "backtrace",
#ifdef LAB_LOCK
  [SYS_cpupin]   = "cpupin",
  [SYS_rwlktest] = "rwlktest",
#endif
  [SYS_mmap]    = "mmap",
  [SYS_bind] = "bind",
  [SYS_unbind] = "unbind",
  [SYS_send] = "send",
  [SYS_recv] = "recv",
  [SYS_munmap]  = "munmap",
};


// Syscall sandbox: a set bit num in sandbox_mask blocks syscall num.
// open/exec of exactly sandbox_path are still allowed. An empty
// sandbox_path means "no exception": interpose() clears it when a second
// call names a different path, and open("") would otherwise match it and
// reach the cwd through namei("").
static int
sandbox_denied(struct proc *p, int num)
{
  char path[MAXPATH];

  if(p->denied & (1ULL << num))
    return 1;
  if((p->sandbox_mask & (1ULL << num)) == 0)
    return 0;

  if((num == SYS_open || num == SYS_exec) && p->sandbox_path[0] != 0) {
    if(argstr(0, path, sizeof(path)) >= 0 &&
       strncmp(path, p->sandbox_path, MAXPATH) == 0)
      return 0;
  }

  return 1;
}


void
syscall(void)
{
  uint64 num, ret;
  struct proc *p = myproc();

  num = p->trapframe->a7;
  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    if(sandbox_denied(p, num))
      ret = sbdeny(num);
    else
      ret = syscalls[num]();

    p->trapframe->a0 = ret;

    if((p->trace_mask & (1ULL << num)) != 0) {
      printf("%d: syscall %s -> %ld\n",
             p->pid, syscall_names[num], ret);
    }
  } else {
    printf("%d %s: unknown sys call %lu\n",
           p->pid, p->name, num);
    p->trapframe->a0 = -1;
  }
}

static struct spinlock auditlock;
static struct sbevent history[SB_HISTORY];
static uint64 sequence;

void
auditinit(void)
{
  initlock(&auditlock, "audit");
}

int
sbdeny(int num)
{
  struct proc *p = myproc();
  acquire(&auditlock);
  struct sbevent *e = &history[sequence % SB_HISTORY];
  e->sequence = ++sequence;
  e->pid = p->pid;
  safestrcpy(e->name, p->name, sizeof(e->name));
  safestrcpy(e->call, syscall_names[num], sizeof(e->call));
  release(&auditlock);
  return -1;
}

// Read by age, newest first. Never copy to user memory under the spinlock.
uint64
sys_sbaudit(void)
{
  int age;
  uint64 dst;
  argint(0, &age);
  argaddr(1, &dst);
  if(age < 0 || age >= SB_HISTORY)
    return -1;
  acquire(&auditlock);
  struct sbevent e = history[(sequence - 1 - age) % SB_HISTORY];
  release(&auditlock);
  if(!e.sequence)
    return 0;
  return copyout(myproc()->pagetable, dst, (char*)&e, sizeof(e)) < 0 ? -1 : 1;
}
