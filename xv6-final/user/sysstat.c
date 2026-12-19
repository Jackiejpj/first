// sysstat: kernel data-structure query tool (final task requirement 3).
//
// Prints the two counters the sysinfo() system call collects by walking
// kernel structures: free memory (bytes on the per-CPU free lists plus
// whole free 2 MiB superpages) and the number of process-table slots in
// use (every state except UNUSED, so zombies awaiting wait() count too).
// Lock and run-queue statistics are printed by the separate `stats` tool.

#include "kernel/types.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

int
main(void)
{
  struct sysinfo info;
  if(sysinfo(&info) < 0){
    fprintf(2, "sysstat: sysinfo failed\n");
    exit(1);
  }
  printf("sysstat: free_bytes=%lu active_processes=%lu\n", info.freemem, info.nproc);
  exit(0);
}
