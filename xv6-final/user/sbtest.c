#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static void
showopen(char *name)
{
  int fd = open(name, O_RDONLY);
  if(fd < 0)
    printf("sbtest: open %s denied\n", name);
  else {
    printf("sbtest: open %s ok\n", name);
    close(fd);
  }
}

int
main(int argc, char **argv)
{
  int r;

  if(argc != 2) {
    fprintf(2, "usage: sbtest getpid|fork|escape|forkpath\n");
    exit(1);
  }

  if(strcmp(argv[1], "getpid") == 0) {
    printf("sbtest: getpid ret %d\n", getpid());
  } else if(strcmp(argv[1], "fork") == 0) {
    r = fork();
    if(r == 0) {
      printf("sbtest: CHILD RAN\n");
      exit(0);
    }
    if(r > 0)
      wait(0);
    printf("sbtest: fork ret %d\n", r);
  } else if(strcmp(argv[1], "escape") == 0) {
    interpose(0, 0);
    interpose(0, "README");
    showopen("README");
  } else if(strcmp(argv[1], "forkpath") == 0) {
    r = fork();
    if(r == 0) {
      showopen("README");
      showopen("exec.sh");
      exit(0);
    }
    if(r > 0)
      wait(0);
  } else {
    fprintf(2, "sbtest: unknown test\n");
    exit(1);
  }

  printf("sbtest: alive\n");
  exit(0);
}