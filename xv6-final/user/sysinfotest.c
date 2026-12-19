#include "kernel/types.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

#define TEST_PGSIZE 4096

static void
fail(char *msg)
{
  printf("sysinfotest: FAIL: %s\n", msg);
  exit(1);
}

int
main(void)
{
  struct sysinfo before, after;
  int fds[2];
  int pid;
  char ch = 'x';

  if(sysinfo(&before) < 0)
    fail("initial sysinfo");

  if(sbrk(TEST_PGSIZE) == SBRK_ERROR)
    fail("sbrk");
  if(sysinfo(&after) < 0)
    fail("sysinfo after sbrk");
  if(after.freemem + TEST_PGSIZE > before.freemem)
    fail("freemem did not decrease");
  if(sbrk(-TEST_PGSIZE) == SBRK_ERROR)
    fail("shrink sbrk");

  if(pipe(fds) < 0)
    fail("pipe");
  if(sysinfo(&before) < 0)
    fail("sysinfo before fork");

  pid = fork();
  if(pid < 0)
    fail("fork");
  if(pid == 0) {
    close(fds[1]);
    read(fds[0], &ch, 1);
    close(fds[0]);
    exit(0);
  }

  close(fds[0]);
  if(sysinfo(&after) < 0) {
    write(fds[1], &ch, 1);
    close(fds[1]);
    wait(0);
    fail("sysinfo after fork");
  }
  if(after.nproc != before.nproc + 1) {
    write(fds[1], &ch, 1);
    close(fds[1]);
    wait(0);
    fail("nproc did not increase by one");
  }

  write(fds[1], &ch, 1);
  close(fds[1]);
  wait(0);

  if(sysinfo(&after) < 0)
    fail("final sysinfo");
  printf("freemem=%ld nproc=%ld\n", after.freemem, after.nproc);
  printf("sysinfotest: OK\n");
  exit(0);
}