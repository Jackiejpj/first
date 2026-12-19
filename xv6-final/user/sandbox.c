#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

static void
usage(void)
{
  fprintf(2, "usage: sandbox mask path command [args ...]\n");
  exit(1);
}

int
main(int argc, char **argv)
{
  char *cmdargv[MAXARG];
  int i, ncmd, pid;

  if(argc < 4)
    usage();
  unsigned long mask;
  if(parsemask(argv[1], &mask) < 0)
    usage();

  ncmd = argc - 3;
  if(ncmd >= MAXARG)
    usage();
  for(i = 0; i < ncmd; i++)
    cmdargv[i] = argv[i + 3];
  cmdargv[ncmd] = 0;

  pid = fork();
  if(pid < 0) {
    fprintf(2, "sandbox: fork failed\n");
    exit(1);
  }

  if(pid == 0) {
    if(interpose(mask, argv[2]) < 0) {
      fprintf(2, "sandbox: interpose failed\n");
      exit(1);
    }
    exec(cmdargv[0], cmdargv);
    fprintf(2, "sandbox: exec %s failed\n", cmdargv[0]);
    exit(1);
  }

  wait(0);
  exit(0);
}