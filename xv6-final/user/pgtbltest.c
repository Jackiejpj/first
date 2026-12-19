#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"
#include "kernel/vm.h"

#define SZ (8 * SUPERPGSIZE)

void print_pgtbl();
void err(char *);
extern char *testname;
void print_kpgtbl();
void ugetpid_test();
void superpg_fork();
void superpg_free();
void pgaccess_test();

#if XV6_SUPERPAGES
// With a one-extent pool, a child's write must split its mapping.
static void
single_super_cow(void)
{
  testname = "single_super_cow";
  uint64 start = (uint64)sbrk(0);
  uint64 base = SUPERPGROUNDUP(start);
  int bytes = base + SUPERPGSIZE - start;
  if(sbrk(bytes) == SBRK_ERROR)
    err("sbrk failed");
  char *data = (char *)base;
  *data = 'p';
  if(pgpte(data) != pgpte(data + PGSIZE))
    err("missing superpage");

  int pid = fork();
  if(pid < 0)
    err("fork failed");
  if(pid == 0){
    if((pgpte(data) & (PTE_W | PTE_COW)) != PTE_COW)
      err("missing COW flag");
    *data = 'c';
    if(*data != 'c')
      err("child write failed");
#if XV6_SUPERPAGE_COUNT == 1
    if(pgpte(data) == pgpte(data + PGSIZE))
      err("one-extent pool did not split the child mapping");
#endif
    exit(0);
  }
  int status;
  if(wait(&status) != pid || status || *data != 'p')
    err("parent contents or child status");
  if(sbrk(-bytes) == SBRK_ERROR)
    err("shrink failed");
  printf("single_super_cow: OK\n");
}
#endif

int
main(int argc, char *argv[])
{
  print_pgtbl();
  ugetpid_test();
  print_kpgtbl();
  pgaccess_test();
#if XV6_SUPERPAGES
  single_super_cow();
  if(XV6_SUPERPAGE_COUNT >= 8){
    superpg_fork();
    superpg_free();
  } else {
    printf("superpage stress skipped: fewer than 8 reserved extents\n");
  }
#else
  char *base = sbrk(2 * SUPERPGSIZE);
  if(base == SBRK_ERROR)
    err("4KB-only allocation failed");
  uint64 aligned = SUPERPGROUNDUP((uint64)base);
  uint64 first = pgpte((void *)aligned);
  uint64 next = pgpte((void *)(aligned + PGSIZE));
  if(!first || !next || PTE2PA(first) == PTE2PA(next))
    err("found a superpage with SUPERPAGES=0");
  if(sbrk(-2 * SUPERPGSIZE) == SBRK_ERROR)
    err("4KB-only deallocation failed");
  printf("4KB-only mapping: OK\n");
#endif
  printf("pgtbltest: all tests succeeded\n");
  exit(0);
}

char *testname = "???";

void
err(char *why)
{
  printf("pgtbltest: %s failed: %s, pid=%d\n", testname, why, getpid());
  exit(1);
}

void
print_pte(uint64 va)
{
    pte_t pte = (pte_t) pgpte((void *) va);
    printf("va 0x%lx pte 0x%lx pa 0x%lx perm 0x%lx\n", va, pte, PTE2PA(pte), PTE_FLAGS(pte));
}

void
print_pgtbl()
{
  printf("print_pgtbl starting\n");
  for (uint64 i = 0; i < 10; i++) {
    print_pte(i * PGSIZE);
  }
  uint64 top = MAXVA/PGSIZE;
  for (uint64 i = top-10; i < top; i++) {
    print_pte(i * PGSIZE);
  }
  printf("print_pgtbl: OK\n");
}

void
ugetpid_test()
{
  int i;

  printf("ugetpid_test starting\n");
  testname = "ugetpid_test";

  if(getpid() != ugetpid())
    err("mismatched PID #1");

  for (i = 0; i < 64; i++) {
    int ret = fork();
    if (ret != 0) {
      wait(&ret);
      if (ret != 0)
        exit(1);
      continue;
    }
    if (getpid() != ugetpid())
      err("mismatched PID #2");
    exit(0);
  }
  printf("ugetpid_test: OK\n");
}

void
print_kpgtbl()
{
  printf("print_kpgtbl starting\n");
  kpgtbl();
  printf("print_kpgtbl: OK\n");
}

void
pgaccess_test()
{
  char *buf;
  uint64 abits;
  uint64 expected;

  printf("pgaccess_test starting\n");
  testname = "pgaccess_test";

  buf = malloc(32 * PGSIZE);
  if(buf == 0)
    err("malloc failed");

  // Clear access bits left by allocation or allocator bookkeeping.
  if(pgaccess(buf, 32, &abits) < 0)
    err("pgaccess baseline failed");

  buf[PGSIZE * 1] += 1;
  buf[PGSIZE * 2] += 1;
  buf[PGSIZE * 30] += 1;

  if(pgaccess(buf, 32, &abits) < 0)
    err("pgaccess failed");

  expected = (1ULL << 1) | (1ULL << 2) | (1ULL << 30);
  if(abits != expected)
    err("incorrect access bits set");

  // The previous call cleared all reported A bits.
  if(pgaccess(buf, 32, &abits) < 0)
    err("pgaccess clear check failed");
  if(abits != 0)
    err("access bits were not cleared");

  free(buf);
  printf("pgaccess_test: OK\n");
}

void
supercheck(char *end)
{
  pte_t last_pte = 0;
  uint64 a = (uint64) end;
  uint64 s = SUPERPGROUNDUP(a);

  for (; a < s; a += PGSIZE) {
    pte_t pte = (pte_t) pgpte((void *) a);
    if (pte == 0) {
      err("no pte");
    }
  }

  for (uint64 p = s;  p < s + 512 * PGSIZE; p += PGSIZE) {
    pte_t pte = (pte_t) pgpte((void *) p);
    if(pte == 0)
      err("no pte");
    if ((uint64) last_pte != 0 && pte != last_pte) {
        err("pte different");
    }
    if((pte & (PTE_V | PTE_R)) != (PTE_V | PTE_R) ||
       ((pte & PTE_W) == 0 && (pte & PTE_COW) == 0)){
      err("pte wrong");
    }
    last_pte = pte;
  }

  for(int i = 0; i < 512 * PGSIZE; i += PGSIZE){
    *(int*)(s+i) = i;
  }

  for(int i = 0; i < 512 * PGSIZE; i += PGSIZE){
    if(*(int*)(s+i) != i)
      err("wrong value");
  }
}


void
superpg_fork()
{
  int pid;
  
  printf("superpg_fork starting\n");
  testname = "superpg_fork";
  
  char *end = sbrk(SZ);
  if (end == 0 || end == SBRK_ERROR)
    err("sbrk failed");

  // end may not be page-aligned if an earlier malloc() grew the heap.
  // Probe the first complete page added by this sbrk(), since that page
  // must be unmapped when the allocation is released.
  char *freed_page = (char *)PGROUNDUP((uint64)end);

  // check if parent has super pages
  supercheck(end);
  if((pid = fork()) < 0) {
    err("fork");
  } else if(pid == 0) {
    uint64 base = SUPERPGROUNDUP((uint64)end);
    pte_t pte = pgpte((void *)base);
    if((pte & (PTE_W | PTE_COW)) != PTE_COW)
      err("child superpage is not read-only COW");
    supercheck(end);
    *(volatile int *)base = -123;
    exit(0);
  } else {
    int status;
    wait(&status);
    if(status != 0)
      err("child failed superpage COW");
    if(*(volatile int *)SUPERPGROUNDUP((uint64)end) != 0)
      err("child modified parent's superpage");
  }

  // free super pages
  sbrk(-SZ);
  if((pid = fork()) < 0) {
    err("fork");
  } else if(pid == 0) {
    // reference freed memory; this should result in page fault and
    // the kernel should kill the child.
    *freed_page = '9';
  } else {
    int status;
    wait(&status);
    if (status == 0) {
      err("child was able to reference free memory\n");
      exit(1);
    }
  }  
  printf("superpg_fork: OK\n");  
}

void
superpg_free()
{
  int pid;
  
  printf("superpg_free starting\n");
  testname = "superpg_free";

  char *end = sbrk(SZ);
  if (end == 0 || end == SBRK_ERROR)
    err("sbrk failed");

  // free pages beyond a super page
  char *a = sbrk(0);
  uint64 s = SUPERPGROUNDDOWN((uint64) a);
  sbrk(-((uint64) a-s));
  a = sbrk(0);

  pte_t pte1 = (pte_t) pgpte((void *) a-PGSIZE);
  pte_t pte2 = (pte_t) pgpte((void *) a-2*PGSIZE);
  if (pte1 != pte2) {
    err("not a super page");
  }
  
  // write to the last 8192-byte section of a super page
  * (a - PGSIZE + 1) = '8';
  * (a - 2*PGSIZE + 1) = '9';

  // free last 4096 bytes of a super page
  sbrk(-PGSIZE);
  a = sbrk(0);

  if (*(a - PGSIZE + 1) != '9') {
    err("lost content after freeing part of super page");
  }

  if((pid = fork()) < 0) {
    err("fork");
  } else if(pid == 0) {
     // the memory at address a shouldn't be in the child's address
     // space, since the parent freed it. The following reference
     // should result in page fault and the kernel should kill the
     // child.
    if (* (a + 1) == '9') {
      exit(0);
    }
  } else {
    int status;
    wait(&status);
    if (status == 0) {
      err("child was able to reference free memory\n");
      exit(1);
    }
  }

  pte1 = (pte_t) pgpte((void *) a);
  if(pte1 != 0) {
    err("pte for freed memory is valid");
  }

  s = SUPERPGROUNDDOWN((uint64) a);
  for (; (uint64) a > s; a -= PGSIZE) {
    a = sbrk(-PGSIZE);
    pte1 = (pte_t) pgpte(sbrk(0));
    if(pte1 != 0) {
      err("page hasn't been freed");
    }
  }
  
  printf("superpg_free: OK\n");  
}
