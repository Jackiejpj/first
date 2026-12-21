#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "kernel/sandbox.h"
#include "user/user.h"

#define CHECK(x) do { if(!(x)){ printf("sbsecure failed at %d\n", __LINE__); exit(1); } } while(0)

int
main(int argc, char **argv)
{
  if(argc == 2){
    CHECK(open("sbdata", O_RDONLY) == -1);
    CHECK(bind(21500) == -1);
    exit(0);
  }
  unlink("sbdata");
  unlink("sbhard");
  unlink("sbsoft");
  int fd = open("sbdata", O_CREATE | O_RDWR);
  CHECK(fd >= 0 && write(fd, "x", 1) == 1);
  CHECK(link("sbdata", "sbhard") == 0 && symlink("sbdata", "sbsoft") == 0);
  int pid = fork(), status;
  CHECK(pid >= 0);
  if(!pid){
    void *m = mmap(0, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != (void*)-1 && sbpolicy(SB_READONLY, -1, 0) == -1);
    CHECK(munmap(m, 4096) == 0);
    CHECK(sbpolicy(SB_FILE_RO, fd, SB_NETWORK) == 0);
    CHECK(open("sbhard", O_TRUNC) == -1 && open("sbsoft", O_RDWR) == -1);
    CHECK(unlink("sbhard") == -1 && link("sbdata", "sbnew") == -1);
    CHECK(mkdir("sbdir") == 0 && unlink("sbdir") == 0);
    CHECK(write(fd, "y", 1) == -1 && open("./sbdata", O_RDONLY) >= 0);
    CHECK(mmap(0, 4096, PROT_WRITE, MAP_SHARED, fd, 0) == (void*)-1);
    CHECK(sbpolicy(SB_HIDE, fd, 0) == 0 && sbpolicy(0, -1, 0) == 0);
    char c;
    CHECK(read(fd, &c, 1) == -1 && open("sbsoft", O_RDONLY) == -1);
    CHECK(sbpolicy(SB_READONLY, -1, 0) == 0);
    CHECK(open("sbnew", O_CREATE) == -1 && unlink("sbhard") == -1);
    int child = fork();
    CHECK(child >= 0);
    if(!child){
      char *args[] = {"sbsecure", "child", 0};
      exec(args[0], args);
      exit(1);
    }
    CHECK(wait(&status) == child && status == 0);
    exit(0);
  }
  CHECK(wait(&status) == pid && status == 0);
  struct sbevent e;
  CHECK(sbaudit(0, &e) == 1 && !strcmp(e.call, "bind"));
  CHECK(write(fd, "z", 1) == 1);
  close(fd);
  unlink("sbsoft");
  unlink("sbhard");
  unlink("sbdata");
  printf("sbsecure: PASS\n");
  exit(0);
}
