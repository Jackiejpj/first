// oscheck: system-call test tool set (final task requirement 2).
//
// Each section exercises one area through ordinary system calls and checks
// the results, exiting with "oscheck: FAIL <step>" on the first mismatch:
//
//   timer       pause()/uptime() advance with timer interrupts, and the
//               sigalarm() upcall is delivered from the timer interrupt
//   process     fork/exit/wait status, exec with arguments, kill of a
//               blocked process, distinct PIDs
//   IPC         pipe payload, EOF, and flow control past the pipe buffer
//   sync        a pipe barrier (no one passes until all arrive) and a
//               mutual-exclusion counter protected by a link()-based lock
//   metadata    directory and file types, inode numbers, sizes, link counts
//               and directory entries
//
// Usage: oscheck            run all sections
//        oscheck exec-child internal: target of the exec test

#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "kernel/fs.h"
#include "user/user.h"

#define EXEC_STATUS 42   // exit code of "oscheck exec-child"
#define NWORKER 4        // concurrent processes in the sync tests
#define NROUND 10        // critical sections per worker
#define BIGPIPE 4096     // larger than the kernel pipe buffer (512 bytes)

static void
check(int ok, const char *step)
{
  if(!ok){
    fprintf(2, "oscheck: FAIL %s\n", step);
    exit(1);
  }
}

// ---------------------------------------------------------------- timer

static volatile int alarms;

static void
on_alarm(void)
{
  alarms++;
  sigreturn();
}

static void
test_timer(void)
{
  int start = uptime();
  check(pause(2) == 0 && uptime() - start >= 2, "timer interrupts");

  // Busy-wait (no sleeping) so only the timer interrupt can deliver alarms.
  alarms = 0;
  check(sigalarm(1, on_alarm) == 0, "sigalarm");
  start = uptime();
  while(alarms < 3 && uptime() - start < 100)
    ;
  sigalarm(0, 0);
  check(alarms >= 3, "timer upcall");
  printf("oscheck: timer PASS\n");
}

// -------------------------------------------------------------- process

static void
test_process(void)
{
  int status;

  // fork + exit + wait: the parent sees the child's PID and exit code.
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0)
    exit(7);
  check(pid != getpid(), "distinct pid");
  check(wait(&status) == pid && status == 7, "wait status");

  // exec replaces the image and passes argv.
  pid = fork();
  check(pid >= 0, "fork for exec");
  if(pid == 0){
    char *argv[] = { "oscheck", "exec-child", 0 };
    exec("/oscheck", argv);
    exit(1);   // only reached if exec failed
  }
  check(wait(&status) == pid && status == EXEC_STATUS, "exec");

  // kill: a child blocked forever in read() is terminated (status -1).
  int fds[2];
  check(pipe(fds) == 0, "pipe for kill");
  pid = fork();
  check(pid >= 0, "fork for kill");
  if(pid == 0){
    char c;
    close(fds[1]);
    read(fds[0], &c, 1);   // never returns normally: the write end stays open
    exit(0);
  }
  close(fds[0]);
  pause(1);
  check(kill(pid) == 0, "kill");
  check(wait(&status) == pid && status == -1, "killed status");
  close(fds[1]);
  printf("oscheck: process management PASS\n");
}

// ------------------------------------------------------------------ IPC

static void
test_ipc(void)
{
  int fds[2], status;
  char message[3];

  check(pipe(fds) == 0, "pipe");
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    close(fds[0]);
    if(write(fds[1], "ipc", 3) != 3)
      exit(1);
    // More than the pipe buffer: the writer must block until we drain it.
    char block[256];
    for(int i = 0; i < sizeof(block); i++)
      block[i] = i;
    for(int sent = 0; sent < BIGPIPE; sent += sizeof(block))
      if(write(fds[1], block, sizeof(block)) != sizeof(block))
        exit(1);
    close(fds[1]);
    exit(0);
  }
  close(fds[1]);
  check(read(fds[0], message, sizeof(message)) == sizeof(message) &&
        memcmp(message, "ipc", sizeof(message)) == 0, "pipe payload");
  int got = 0, bad = 0, n;
  char buf[100];
  while((n = read(fds[0], buf, sizeof(buf))) > 0){
    for(int i = 0; i < n; i++)
      if((unsigned char)buf[i] != (unsigned char)((got + i) % 256))
        bad = 1;
    got += n;
  }
  check(n == 0, "pipe EOF");
  check(got == BIGPIPE && !bad, "pipe flow control");
  close(fds[0]);
  check(wait(&status) == pid && status == 0, "pipe writer status");
  printf("oscheck: IPC PASS\n");
}

// ----------------------------------------------- synchronization / mutex

// Read the shared counter file (0 if empty).
static int
read_counter(const char *name)
{
  int fd = open(name, O_RDONLY), value = 0;
  if(fd < 0 || read(fd, &value, sizeof(value)) < 0)
    value = -1000000;
  close(fd);
  return value;
}

static void
write_counter(const char *name, int value)
{
  int fd = open(name, O_WRONLY | O_TRUNC);
  if(fd < 0 || write(fd, &value, sizeof(value)) != sizeof(value))
    exit(1);
  close(fd);
}

static void
test_sync(void)
{
  int arrive[2], go[2], status;

  // Barrier: every worker announces itself, then blocks until released.
  // The parent releases them only after all NWORKER arrivals.
  check(pipe(arrive) == 0 && pipe(go) == 0, "barrier pipes");
  for(int i = 0; i < NWORKER; i++){
    int pid = fork();
    check(pid >= 0, "barrier fork");
    if(pid == 0){
      char c = 'a';
      close(arrive[0]);
      close(go[1]);
      write(arrive[1], &c, 1);
      exit(read(go[0], &c, 1) == 1 && c == 'g' ? 0 : 1);
    }
  }
  close(arrive[1]);
  close(go[0]);
  char c;
  for(int i = 0; i < NWORKER; i++)
    check(read(arrive[0], &c, 1) == 1, "barrier arrive");
  // Nobody may have finished yet: they are all still waiting on go.
  for(int i = 0; i < NWORKER; i++){
    c = 'g';
    check(write(go[1], &c, 1) == 1, "barrier release");
  }
  for(int i = 0; i < NWORKER; i++)
    check(wait(&status) > 0 && status == 0, "barrier worker");
  close(arrive[0]);
  close(go[1]);

  // Mutual exclusion: link() is atomic in the file system, so it works as
  // test-and-set. Each worker increments a shared counter with a racy
  // read-modify-write inside the critical section; any overlap would lose
  // updates and leave the counter short of NWORKER * NROUND.
  const char *base = "osc.lockbase", *lock = "osc.lock", *counter = "osc.counter";
  unlink(lock);
  int fd = open(base, O_CREATE | O_RDWR | O_TRUNC);
  check(fd >= 0, "lock base");
  close(fd);
  fd = open(counter, O_CREATE | O_RDWR | O_TRUNC);
  check(fd >= 0, "counter");
  close(fd);
  write_counter(counter, 0);

  for(int i = 0; i < NWORKER; i++){
    int pid = fork();
    check(pid >= 0, "mutex fork");
    if(pid == 0){
      for(int r = 0; r < NROUND; r++){
        while(link(base, lock) != 0)   // acquire
          ;
        // Separate open/read and open/write calls: without the lock,
        // two workers could read the same value and lose an increment.
        int v = read_counter(counter);
        write_counter(counter, v + 1);
        if(unlink(lock) != 0)          // release
          exit(1);
      }
      exit(0);
    }
  }
  for(int i = 0; i < NWORKER; i++)
    check(wait(&status) > 0 && status == 0, "mutex worker");
  check(read_counter(counter) == NWORKER * NROUND, "mutual exclusion");
  unlink(counter);
  unlink(base);
  printf("oscheck: synchronization and mutual exclusion PASS\n");
}

// ------------------------------------------------------------- metadata

// Return 1 if directory "." contains an entry called name.
static int
dir_has(const char *name)
{
  struct dirent de;
  int fd = open(".", O_RDONLY), found = 0;
  if(fd < 0)
    return 0;
  while(read(fd, &de, sizeof(de)) == sizeof(de))
    if(de.inum != 0 && strcmp(de.name, name) == 0)
      found = 1;
  close(fd);
  return found;
}

static void
test_metadata(void)
{
  // Per-run directory name ("osc" + pid) so runs do not collide.
  char dir[DIRSIZ] = "osc";
  int n = getpid();
  int length = 3;
  do {
    dir[length++] = '0' + n % 10;
    n /= 10;
  } while(n && length < sizeof(dir) - 1);
  dir[length] = 0;

  struct stat st, st2;
  check(mkdir(dir) == 0 && chdir(dir) == 0, "directory");
  check(stat(".", &st) == 0 && st.type == T_DIR && st.ino > 0 &&
        st.size > 0, "directory metadata");
  check(stat("..", &st2) == 0 && st2.type == T_DIR && st2.ino != st.ino,
        "parent directory metadata");

  int fd = open("sample", O_CREATE | O_RDWR | O_TRUNC);
  check(fd >= 0 && write(fd, "data", 4) == 4, "file");
  check(fstat(fd, &st) == 0 && st.type == T_FILE &&
        st.size == 4 && st.nlink == 1 && st.ino > 0, "file metadata");
  close(fd);
  check(dir_has("sample"), "directory entry");

  // A hard link shares the inode and raises the link count.
  check(link("sample", "alias") == 0, "link");
  check(stat("alias", &st2) == 0 && st2.ino == st.ino && st2.nlink == 2,
        "link metadata");
  check(unlink("alias") == 0 && stat("sample", &st2) == 0 && st2.nlink == 1 &&
        !dir_has("alias"), "unlink metadata");

  check(unlink("sample") == 0 && chdir("..") == 0 && unlink(dir) == 0, "cleanup");
  printf("oscheck: directory and file metadata PASS\n");
}

int
main(int argc, char *argv[])
{
  if(argc == 2 && strcmp(argv[1], "exec-child") == 0)
    exit(EXEC_STATUS);

  test_timer();
  test_process();
  test_ipc();
  test_sync();
  test_metadata();
  printf("oscheck: ALL PASS\n");
  exit(0);
}
