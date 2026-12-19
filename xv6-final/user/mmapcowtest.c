// mmapcowtest: verify the Task 4 requirements beyond MIT's stock mmaptest.
//
//   1. MAP_PRIVATE + COW across fork():
//      - Before write: parent and child share the SAME physical address (PA)
//        with PTE_COW=1 and PTE_W=0 (verified directly via pgpte()).
//      - After child writes: child gets a NEW physical address with PTE_W=1
//        and PTE_COW=0; parent still sees original data; disk file untouched.
//   2. MAP_SHARED dirty-only writeback (PTE_D):
//      - Page 0 is read only (PTE_D=0), page 1 is written (PTE_D=1).
//      - Disk byte 0 is updated via write() while mapped.
//      - After munmap(), disk byte 0 keeps the write() value (clean page 0
//        was NOT blindly written back), while page 1 has the new data.
//   3. MAP_SHARED live visibility across fork():
//      - Child writes to a shared page; parent reads it from memory directly.
//   4. exec() after mmap():
//      - Dirty MAP_SHARED page is flushed and VMA PTEs are unmapped cleanly
//        without triggering panic("freewalk: leaf").

#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/riscv.h"
#include "kernel/fs.h"
#include "user/user.h"

#define MAP_FAILED ((char *)-1)

static void
check(int ok, const char *msg)
{
  if(!ok){
    fprintf(2, "mmapcowtest: FAIL %s (pid=%d)\n", msg, getpid());
    exit(1);
  }
}

static void
make_two_pages(const char *path, char ch)
{
  char buf[BSIZE];
  unlink(path);
  int fd = open(path, O_CREATE | O_WRONLY);
  check(fd >= 0, "create file");
  memset(buf, ch, BSIZE);
  for(int i = 0; i < (2 * PGSIZE) / BSIZE; i++)
    check(write(fd, buf, BSIZE) == BSIZE, "seed file");
  close(fd);
}

// 1. Verify MAP_PRIVATE genuinely shares physical pages via COW across fork().
static void
test_private_cow(void)
{
  const char *f = "mcow.priv";
  make_two_pages(f, 'A');

  int fd = open(f, O_RDONLY);
  check(fd >= 0, "open priv");
  char *p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  check(p != MAP_FAILED, "mmap priv");
  close(fd);

  // Fault page 0 in via a read so it is present before fork().
  check(p[0] == 'A', "initial read");
  uint64 parent_pa_before = PTE2PA(pgpte(p));
  check(parent_pa_before != 0, "parent pa before fork");

  int pid = fork();
  check(pid >= 0, "fork priv");
  if(pid == 0){
    uint64 child_pte_before = pgpte(p);
    check(PTE2PA(child_pte_before) == parent_pa_before,
          "child shares parent physical page before write");
    check((child_pte_before & (PTE_V | PTE_R | PTE_W | PTE_U | PTE_COW)) ==
          (PTE_V | PTE_R | PTE_U | PTE_COW),
          "child PTE is read-only COW before write");

    // Trigger COW write fault!
    p[0] = 'Z';

    uint64 child_pte_after = pgpte(p);
    check(PTE2PA(child_pte_after) != parent_pa_before,
          "child got a new physical page after COW write");
    check((child_pte_after & (PTE_W | PTE_COW)) == PTE_W,
          "child PTE became writable non-COW");
    check(p[0] == 'Z' && p[1] == 'A', "child data intact");
    exit(0);
  }

  int st = -1;
  check(wait(&st) == pid && st == 0, "priv child status");
  check(p[0] == 'A', "parent data untouched");
  check(munmap(p, PGSIZE) == 0, "munmap priv");

  // Source file must remain untouched.
  char c = 0;
  fd = open(f, O_RDONLY);
  check(fd >= 0 && read(fd, &c, 1) == 1 && c == 'A', "file untouched");
  close(fd);
  unlink(f);
  printf("mmapcowtest: MAP_PRIVATE + COW PASS\n");
}

// 2. Verify MAP_SHARED writes back ONLY dirty (PTE_D=1) pages.
static void
test_shared_dirty_only(void)
{
  const char *f = "mcow.dirty";
  make_two_pages(f, 'A');

  int fd = open(f, O_RDWR);
  check(fd >= 0, "open dirty");
  char *p = mmap(0, 2 * PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  check(p != MAP_FAILED, "mmap dirty");
  close(fd);

  // Page 0: read-only touch (clean, PTE_D == 0).
  check(p[0] == 'A', "read page 0");
  check((pgpte(p) & PTE_D) == 0, "page 0 PTE_D is 0 after read");

  // Page 1: write touch (dirty, PTE_D == 1).
  p[PGSIZE] = 'D';
  check((pgpte(p + PGSIZE) & PTE_D) != 0, "page 1 PTE_D is 1 after write");

  // Overwrite byte 0 directly on disk while page 0 is mapped clean.
  fd = open(f, O_RDWR);
  check(fd >= 0 && write(fd, "X", 1) == 1, "disk update byte 0");
  close(fd);

  // Unmap both pages: clean page 0 must NOT overwrite 'X'; dirty page 1 MUST write 'D'.
  check(munmap(p, 2 * PGSIZE) == 0, "munmap dirty");

  char buf[PGSIZE];
  fd = open(f, O_RDONLY);
  check(fd >= 0 && read(fd, buf, PGSIZE) == PGSIZE, "read back page 0");
  check(buf[0] == 'X', "clean page 0 was not written back");
  check(read(fd, buf, PGSIZE) == PGSIZE, "read back page 1");
  check(buf[0] == 'D', "dirty page 1 was written back");
  close(fd);
  unlink(f);
  printf("mmapcowtest: MAP_SHARED dirty-only writeback PASS\n");
}

// 3. Verify MAP_SHARED physical-page sharing between parent and child.
static void
test_shared_fork_live(void)
{
  const char *f = "mcow.live";
  make_two_pages(f, 'A');

  int fd = open(f, O_RDWR);
  check(fd >= 0, "open live");
  char *p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  check(p != MAP_FAILED, "mmap live");
  close(fd);

  // Fault page in before fork().
  check(p[0] == 'A', "live read");
  uint64 pa_parent = PTE2PA(pgpte(p));

  int pid = fork();
  check(pid >= 0, "fork live");
  if(pid == 0){
    check(PTE2PA(pgpte(p)) == pa_parent, "shared page same PA in child");
    p[0] = 'S';
    exit(0);
  }
  int st = -1;
  check(wait(&st) == pid && st == 0, "live child status");
  check(p[0] == 'S', "parent sees child's MAP_SHARED write immediately");
  check(munmap(p, PGSIZE) == 0, "munmap live");
  unlink(f);
  printf("mmapcowtest: MAP_SHARED fork sharing PASS\n");
}

// 4. Verify exec() cleanly flushes and unmaps VMAs without panicking.
static void
test_exec_cleanup(void)
{
  const char *f = "mcow.exec";
  make_two_pages(f, 'A');

  int pid = fork();
  check(pid >= 0, "fork exec");
  if(pid == 0){
    int fd = open(f, O_RDWR);
    check(fd >= 0, "open exec");
    char *p = mmap(0, PGSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    check(p != MAP_FAILED, "mmap exec");
    close(fd);
    p[0] = 'E';   // dirty page, intentionally NOT munmap'd before exec!
    char *argv[] = { "mmapcowtest", "exec-ok", 0 };
    exec("/mmapcowtest", argv);
    exit(1);
  }
  int st = -1;
  check(wait(&st) == pid && st == 0, "exec child exited cleanly");

  char c = 0;
  int fd = open(f, O_RDONLY);
  check(fd >= 0 && read(fd, &c, 1) == 1 && c == 'E',
        "dirty MAP_SHARED page flushed by exec()");
  close(fd);
  unlink(f);
  printf("mmapcowtest: exec VMA cleanup PASS\n");
}

int
main(int argc, char *argv[])
{
  if(argc == 2 && strcmp(argv[1], "exec-ok") == 0)
    exit(0);

  test_private_cow();
  test_shared_dirty_only();
  test_shared_fork_live();
  test_exec_cleanup();
  printf("mmapcowtest: ALL PASS\n");
  exit(0);
}