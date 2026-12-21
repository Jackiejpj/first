// Saved registers for kernel context switches.
struct context {
  uint64 ra;
  uint64 sp;

  // callee-saved
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 s9;
  uint64 s10;
  uint64 s11;
};

// Per-CPU state.
struct cpu {
  struct proc *proc;          // The process running on this cpu, or null.
  struct context context;     // swtch() here to enter scheduler().
  int noff;                   // Depth of push_off() nesting.
  int intena;                 // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

// per-process data for the trap handling code in trampoline.S.
// sits in a page by itself just under the trampoline page in the
// user page table. not specially mapped in the kernel page table.
// uservec in trampoline.S saves user registers in the trapframe,
// then initializes registers from the trapframe's
// kernel_sp, kernel_hartid, kernel_satp, and jumps to kernel_trap.
// usertrapret() and userret in trampoline.S set up
// the trapframe's kernel_*, restore user registers from the
// trapframe, switch to the user page table, and enter user space.
// the trapframe includes callee-saved user registers like s0-s11 because the
// return-to-user path via usertrapret() doesn't return through
// the entire kernel call stack.
struct trapframe {
  /*   0 */ uint64 kernel_satp;   // kernel page table
  /*   8 */ uint64 kernel_sp;     // top of process's kernel stack
  /*  16 */ uint64 kernel_trap;   // usertrap()
  /*  24 */ uint64 epc;           // saved user program counter
  /*  32 */ uint64 kernel_hartid; // saved kernel tp
  /*  40 */ uint64 ra;
  /*  48 */ uint64 sp;
  /*  56 */ uint64 gp;
  /*  64 */ uint64 tp;
  /*  72 */ uint64 t0;
  /*  80 */ uint64 t1;
  /*  88 */ uint64 t2;
  /*  96 */ uint64 s0;
  /* 104 */ uint64 s1;
  /* 112 */ uint64 a0;
  /* 120 */ uint64 a1;
  /* 128 */ uint64 a2;
  /* 136 */ uint64 a3;
  /* 144 */ uint64 a4;
  /* 152 */ uint64 a5;
  /* 160 */ uint64 a6;
  /* 168 */ uint64 a7;
  /* 176 */ uint64 s2;
  /* 184 */ uint64 s3;
  /* 192 */ uint64 s4;
  /* 200 */ uint64 s5;
  /* 208 */ uint64 s6;
  /* 216 */ uint64 s7;
  /* 224 */ uint64 s8;
  /* 232 */ uint64 s9;
  /* 240 */ uint64 s10;
  /* 248 */ uint64 s11;
  /* 256 */ uint64 t3;
  /* 264 */ uint64 t4;
  /* 272 */ uint64 t5;
  /* 280 */ uint64 t6;
};

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

#define NQUEUE 4
#define BOOST_INTERVAL 50

#define NVMA 16

// Virtual Memory Area describing one mmap() file mapping.
struct vma {
  int used;              // 1 if this slot is active
  uint64 addr;           // page-aligned start virtual address
  uint64 length;         // requested length in bytes
  int prot;              // PROT_READ / PROT_WRITE / PROT_EXEC
  int flags;             // MAP_SHARED or MAP_PRIVATE
  struct file *f;        // mapped file (owns an extra reference via filedup)
  uint64 offset;         // file offset corresponding to addr (page-aligned)
};

// Per-process state
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state;        // Process state
  void *chan;                  // If non-zero, sleeping on chan
  int killed;                  // If non-zero, have been killed
  int xstate;                  // Exit status to be returned to parent's wait
  int pid;                     // Process ID
#ifdef LAB_LOCK
  int pinned_cpu;  // -1: any CPU; otherwise only the specified CPU.
#endif
  int policy;                  // SCHED_FAIR or SCHED_RT
  uint64 vruntime;             // Weighted CPU time for fair scheduling
  int priority;                // 0 is highest within the policy.
  int slice_ticks;             // Ticks consumed in the current time slice.
  int last_cpu;                // CPU on which this process last ran.
  int on_rq;                   // Protected by the owning runqueue lock.
  uint boost_seen;             // Last global boost generation applied.
  uint64 run_ticks;            // Total timer ticks while running.
  uint64 dispatches;           // Number of scheduler dispatches.
  struct proc *rq_next;        // Intrusive runqueue link.

  // wait_lock must be held when using this:
  struct proc *parent;         // Parent process

  // these are private to the process, so p->lock need not be held.
  uint64 kstack;               // Virtual address of kernel stack
  uint64 sz;                   // Size of process memory (bytes)
  pagetable_t pagetable;       // User page table
  struct trapframe *trapframe; // data page for trampoline.S
  struct usyscall *usyscall;
  uint64 trace_mask;
  uint64 sandbox_mask;
  char sandbox_path[MAXPATH];
  int sandbox_set;
  uint64 denied;               // unconditional, independent of interpose exceptions
  int restrictions;
  struct inode *protected_ip;  // pinned across close, fork and exec

  int alarm_interval;         //>0 use
  int alarm_elapsed;          //the number of ticks
  uint64 alarm_handler;       // hander address in user
  int alarm_active;           //ing
  struct trapframe alarm_saved;

  struct context context;      // swtch() here to run process
  struct file *ofile[NOFILE];  // Open files
  struct vma vmas[NVMA];       // Memory-mapped file regions
  struct inode *cwd;           // Current directory
  char name[16];               // Process name (debugging)
};
