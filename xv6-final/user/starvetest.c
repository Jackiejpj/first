#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define TEST_BOOST_INTERVAL 50

int
main(void)
{
  // Make the next boost far enough away to demonstrate real starvation
  // pressure rather than accidentally waking just before a boost boundary.
  while(uptime() % TEST_BOOST_INTERVAL != 2)
    ;

  int ready[2], go[2], done[2];
  if(pipe(ready) < 0 || pipe(go) < 0 || pipe(done) < 0){
    printf("starvetest: pipe failed\n");
    exit(1);
  }

  int low = fork();
  if(low == 0){
    close(ready[0]);
    close(go[1]);
    close(done[0]);
    cpupin(0);
    if(setpriority(3) < 0)
      exit(1);
    write(ready[1], "r", 1);
    char c;
    read(go[0], &c, 1);
    int start = uptime();
    write(done[1], &start, sizeof(start));
    exit(0);
  }
  if(low < 0){
    printf("starvetest: low fork failed\n");
    exit(1);
  }

  close(ready[1]);
  close(go[0]);
  close(done[1]);
  char ready_byte;
  read(ready[0], &ready_byte, 1);

  int hog = fork();
  if(hog == 0){
    close(ready[0]);
    close(go[1]);
    close(done[0]);
    cpupin(0);
    // Repeatedly yield at the highest level. The low process must
    // still run after the periodic boost.
    for(;;){
      setpriority(0);
      volatile uint64 x = 0;
      for(int i = 0; i < 1000; i++)
        x += i;
      (void)x;
    }
  }
  if(hog < 0){
    printf("starvetest: hog fork failed\n");
    kill(low);
    wait(0);
    exit(1);
  }

  int start = uptime();
  write(go[1], "g", 1);
  int completed;
  int n = read(done[0], &completed, sizeof(completed));
  int elapsed = uptime() - start;
  kill(hog);
  wait(0);
  wait(0);

  if(n != sizeof(completed)){
    printf("starvetest: low-priority process did not complete\n");
    exit(1);
  }
  printf("starvetest: low process completed after %d ticks\n", elapsed);
  if(elapsed < TEST_BOOST_INTERVAL / 2){
    printf("starvetest: FAIL, test did not sustain starvation pressure\n");
    exit(1);
  }
  if(elapsed > TEST_BOOST_INTERVAL + 20){
    printf("starvetest: FAIL, boost latency too high\n");
    exit(1);
  }
  printf("starvetest: PASS\n");
  exit(0);
}
