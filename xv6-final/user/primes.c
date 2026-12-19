#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
fail(const char *message)
{
  fprintf(2, "primes: %s\n", message);
  exit(1);
}

// 从 input_fd 接收一串整数，筛掉当前素数的倍数，
// 再通过新管道把其他整数传递给下一层筛选进程。
static void
sieve(int input_fd)
{
  int prime;
  int number;
  int next_pipe[2];
  int pid;
  int n;


  for(;;){
    n = read(input_fd, &prime, sizeof(prime));
    if(n == 0){
      close(input_fd);
      exit(0);
    }
    if(n != (int)sizeof(prime))
      fail("cannot read prime");

    printf("prime %d\n", prime);

    if(pipe(next_pipe) < 0)
      fail("pipe failed");

    pid = fork();
    if(pid < 0)
      fail("fork failed");

    if(pid == 0){
      close(input_fd);
      close(next_pipe[1]);
      input_fd = next_pipe[0];
      continue;
    }

    close(next_pipe[0]);

    while((n = read(input_fd, &number, sizeof(number))) > 0){
      if(n != (int)sizeof(number))
        fail("incomplete integer from pipe");

      if(number % prime != 0){
        if(write(next_pipe[1], &number, sizeof(number)) != (int)sizeof(number))
          fail("write failed");
      }
    }

    if(n < 0)
      fail("read failed");

    close(input_fd);

    close(next_pipe[1]);
    wait(0);
    exit(0);
  }
}

int
main(int argc, char *argv[])
{
  int first_pipe[2];
  int pid;
  int number;

  if(argc != 1){
    fprintf(2, "usage: primes\n");
    exit(1);
  }

  if(pipe(first_pipe) < 0)
    fail("pipe failed");

  pid = fork();
  if(pid < 0)
    fail("fork failed");

  if(pid == 0){
    close(first_pipe[1]);
    sieve(first_pipe[0]);
    exit(0);
  }

  close(first_pipe[0]);

  for(number = 2; number <= 40; number++){
    if(write(first_pipe[1], &number, sizeof(number)) != (int)sizeof(number))
      fail("write failed");
  }

  close(first_pipe[1]);

  wait(0);
  exit(0);
}