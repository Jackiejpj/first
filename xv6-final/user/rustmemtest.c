#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

#define CHECK(x) do { if(!(x)){ printf("rustmemtest: FAIL line %d\n", __LINE__); exit(1); } } while(0)

static void
cycle(int fd)
{
  char *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  CHECK(p != (void*)-1 && p[0] == 'R');
  for(int j = 1; j < 4096; j++)
    CHECK(p[j] == 0);
  memset(p, 'X', 4096);
  CHECK(munmap(p, 4096) == 0);
}

int
main(void)
{
  struct sysinfo before, after;
  int fd = open("rust.tmp", O_CREATE | O_TRUNC | O_RDWR);
  CHECK(fd >= 0 && write(fd, "R", 1) == 1);
  // Warm page-table levels and settle private stack allocations first.
  cycle(fd);
  CHECK(sysinfo(&before) == 0);
  for(int i = 0; i < 256; i++)
    cycle(fd);
  CHECK(sysinfo(&after) == 0);
  printf("rustmemtest: free bytes %lu -> %lu\n", before.freemem, after.freemem);
  CHECK(before.freemem == after.freemem);
  close(fd);
  unlink("rust.tmp");
  printf("rustmemtest: PASS\n");
  exit(0);
}
