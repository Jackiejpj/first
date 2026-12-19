// regress: regression tests for kernel fixes made during final integration.
//
//   symlink   a link body rewritten through O_NOFOLLOW without a trailing
//             NUL must still resolve correctly (sys_open terminates it)
//   cpupin    pinning is accepted only for harts that actually booted; a
//             pin to a missing CPU used to strand the process forever
//   sandbox   once interpose() clears the allowed path, open("") must stay
//             blocked instead of matching the empty path and opening cwd
//   alarm     exec() drops the old image's alarm handler, so the new image
//             is never sent to a stale handler address
//
// Usage: regress             run all tests
//        regress <name>      run one test (symlink, cpupin, sandbox, alarm)
//        regress alarm-child internal: exec target of the alarm test

#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/param.h"
#include "kernel/syscall.h"
#include "user/user.h"

static void
check(int ok, const char *step)
{
  if(!ok){
    fprintf(2, "regress: FAIL %s\n", step);
    exit(1);
  }
}

static void
test_symlink(void)
{
  char buf[3];
  unlink("/regress.lnk");
  // Body "/README\0" (8 bytes) is overwritten with "//README": still a
  // valid path to README, but now without any NUL inside the inode.
  check(symlink("/README", "/regress.lnk") == 0, "symlink create");
  int fd = open("/regress.lnk", O_NOFOLLOW | O_RDWR);
  check(fd >= 0 && write(fd, "//README", 8) == 8, "rewrite link body");
  close(fd);
  fd = open("/regress.lnk", O_RDONLY);
  check(fd >= 0 && read(fd, buf, 3) == 3 && memcmp(buf, "xv6", 3) == 0,
        "follow unterminated link");
  close(fd);
  check(symlink("", "/regress.empty") < 0, "reject empty target");
  unlink("/regress.lnk");
  printf("regress: symlink OK\n");
}

static void
test_cpupin(void)
{
  int online = 0;
  // Probe every possible id. Each accepted pin must leave us runnable on
  // that hart (a stranded process would hang here and time out the test).
  for(int id = 0; id < NCPU; id++)
    if(cpupin(id) == 0)
      online++;
  check(online >= 1, "pin to an online CPU");
  check(cpupin(NCPU) < 0 && cpupin(-2) < 0, "reject out-of-range ids");
  check(cpupin(-1) == 0, "unpin");
  printf("regress: cpupin OK (%d CPUs accept pins)\n", online);
}

static void
test_sandbox(void)
{
  int status;
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    if(interpose(1ULL << SYS_open, "README") < 0)
      exit(2);
    if(interpose(0, "another") < 0)   // different path: exception removed
      exit(3);
    if(open("", O_RDONLY) >= 0)       // used to open the cwd
      exit(4);
    if(open("README", O_RDONLY) >= 0) // exception really is gone
      exit(5);
    exit(0);
  }
  check(wait(&status) == pid && status == 0, "empty sandbox path stays blocked");
  printf("regress: sandbox OK\n");
}

static void
test_alarm(void)
{
  int status;
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    // A handler address that is not code in the new image: if the alarm
    // survived exec, the child would fault there and be killed (-1).
    sigalarm(2, (void (*)())0x3ffff000);
    char *argv[] = { "regress", "alarm-child", 0 };
    exec("/regress", argv);
    exit(1);
  }
  check(wait(&status) == pid && status == 0, "alarm cleared by exec");
  printf("regress: alarm OK\n");
}

int
main(int argc, char *argv[])
{
  if(argc == 2 && strcmp(argv[1], "alarm-child") == 0){
    // Spin in user mode for several ticks so a stale alarm would fire.
    int start = uptime();
    while(uptime() - start < 5)
      ;
    exit(0);
  }

  struct { char *name; void (*fn)(void); } tests[] = {
    { "symlink", test_symlink }, { "cpupin", test_cpupin },
    { "sandbox", test_sandbox }, { "alarm", test_alarm },
  };
  int ran = 0;
  for(int i = 0; i < sizeof(tests) / sizeof(tests[0]); i++){
    if(argc == 2 && strcmp(argv[1], tests[i].name) != 0)
      continue;
    tests[i].fn();
    ran++;
  }
  if(ran == 0){
    fprintf(2, "usage: regress [symlink|cpupin|sandbox|alarm]\n");
    exit(1);
  }
  if(argc == 1)
    printf("regress: ALL PASS\n");
  exit(0);
}
