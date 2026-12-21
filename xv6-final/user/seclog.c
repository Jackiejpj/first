#include "kernel/types.h"
#include "kernel/sandbox.h"
#include "user/user.h"

int
main(void)
{
  struct sbevent e;
  printf("SEQ PID PROCESS SYSCALL ACTION\n");
  for(int i = 0; i < SB_HISTORY; i++){
    int r = sbaudit(i, &e);
    if(r <= 0)
      exit(r < 0);
    printf("%lu %d %s %s DENIED\n", e.sequence, e.pid, e.name, e.call);
  }
  exit(0);
}
