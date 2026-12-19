// vmmeta: paging-metadata query tool (final task requirement 4).
//
//   vmmeta          print this process's shared USYSCALL page (the PID the
//                   kernel exports through shared memory, read without a
//                   system call), that page's PTE attribute bits, and then
//                   the full Sv39 page-table tree with VA->PA and permissions
//   vmmeta kernel   print the kernel page-table tree (shows 2 MiB superpages)
//
// Exit status is non-zero if the shared page is not exactly V|R|U (it must
// be readable by user code but never writable or executable) or if the
// shared PID disagrees with getpid().

#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc == 2 && strcmp(argv[1], "kernel") == 0)
    exit(kptree() < 0);
  if(argc != 1){
    fprintf(2, "usage: vmmeta [kernel]\n");
    exit(1);
  }

  // ugetpid() reads struct usyscall from the USYSCALL page directly;
  // pgpte() returns the leaf PTE that maps it.
  int pid = getpid();
  uint64 pte = pgpte((void *)USYSCALL);
  printf("vmmeta: shared pid=%d syscall pid=%d\n", ugetpid(), pid);
  printf("vmmeta: USYSCALL PTE=0x%lx V=%d R=%d W=%d X=%d U=%d A=%d D=%d COW=%d\n",
         pte, !!(pte & PTE_V), !!(pte & PTE_R), !!(pte & PTE_W),
         !!(pte & PTE_X), !!(pte & PTE_U), !!(pte & PTE_A),
         !!(pte & PTE_D), !!(pte & PTE_COW));
  if(ugetpid() != pid || (pte & (PTE_V | PTE_R | PTE_W | PTE_X | PTE_U)) !=
                        (PTE_V | PTE_R | PTE_U))
    exit(1);

  // kpgtbl() makes the kernel vmprint() this process's page table.
  exit(kpgtbl() < 0);
}
