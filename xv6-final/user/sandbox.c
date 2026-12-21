#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "kernel/sandbox.h"
#include "user/user.h"

static void
usage(void)
{
  fprintf(2, "sandbox [--readonly|--no-network|--strict] cmd ...\n"
             "sandbox [--hide|--protect] file cmd ...\n"
             "sandbox [--allow|--deny] mask cmd ...\n"
             "sandbox mask path cmd ...\n");
  exit(1);
}

int
main(int argc, char **argv)
{
  int mode = 0, start = 2, legacy = 0, fd = -1;
  unsigned long mask = 0;
  if(argc < 3)
    usage();
  char *opt = argv[1];
  if(!strcmp(opt, "--readonly"))
    mode = SB_READONLY;
  else if(!strcmp(opt, "--no-network"))
    mask = SB_NETWORK;
  else if(!strcmp(opt, "--strict")){
    mode = SB_READONLY;
    mask = ~(SB_BIT(fork) | SB_BIT(exit) | SB_BIT(wait) | SB_BIT(pipe) |
             SB_BIT(read) | SB_BIT(write) | SB_BIT(exec) | SB_BIT(fstat) |
             SB_BIT(chdir) | SB_BIT(dup) | SB_BIT(open) | SB_BIT(close) |
             SB_BIT(getpid) | SB_BIT(sbrk) | SB_BIT(sbpolicy));
  } else {
    start = 3;
    if(argc < 4)
      usage();
    if(!strcmp(opt, "--hide") || !strcmp(opt, "--protect"))
      mode = !strcmp(opt, "--hide") ? SB_HIDE : SB_FILE_RO;
    else if(!strcmp(opt, "--allow") || !strcmp(opt, "--deny")){
      if(parsemask(argv[2], &mask) < 0)
        usage();
      if(!strcmp(opt, "--allow"))
        mask = ~mask;
      if(mask & SB_BIT(exec))
        usage();
      mask &= ~SB_BIT(exit);
    } else {
      legacy = 1;
      if(parsemask(opt, &mask) < 0)
        usage();
    }
  }
  // The shell already forks. Apply the policy to this process before exec.
  if(mode & (SB_HIDE | SB_FILE_RO)){
    fd = open(argv[2], O_RDONLY);
    if(fd < 0){
      fprintf(2, "sandbox: cannot open %s\n", argv[2]);
      exit(1);
    }
  }
  if((legacy ? interpose(mask, argv[2]) : sbpolicy(mode, fd, mask)) < 0){
    fprintf(2, "sandbox: policy rejected\n");
    exit(1);
  }
  if(fd >= 0)
    close(fd);
  exec(argv[start], argv + start);
  fprintf(2, "sandbox: exec %s failed\n", argv[start]);
  exit(1);
}
