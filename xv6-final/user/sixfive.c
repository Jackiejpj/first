#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define BUFFER_SIZE 512
#define INT_MAX_VALUE 2147483647

static const char *delimiters = " -\r\t\n./,";

struct token_state {
  int has_chars;
  int valid_number;
  int value;
};

static void
reset_token(struct token_state *state)
{
  state->has_chars = 0;
  state->valid_number = 1;
  state->value = 0;
}

static void
finish_token(struct token_state *state)
{
  if(state->has_chars && state->valid_number){
    if(state->value % 5 == 0 || state->value % 6 == 0)
      printf("%d\n", state->value);
  }

  reset_token(state);
}

static void
consume_char(struct token_state *state, char c)
{
  int digit;

  if(strchr(delimiters, c) != 0){
    finish_token(state);
    return;
  }

  state->has_chars = 1;

  if(!state->valid_number)
    return;

  if(c < '0' || c > '9'){
    state->valid_number = 0;
    return;
  }

  digit = c - '0';

  if(state->value > (INT_MAX_VALUE - digit) / 10){
    state->valid_number = 0;
    return;
  }

  state->value = state->value * 10 + digit;
}

static int
scan_file(int fd)
{
  char buffer[BUFFER_SIZE];
  struct token_state state;
  int n;
  int i;

  reset_token(&state);

  while((n = read(fd, buffer, sizeof(buffer))) > 0){
    for(i = 0; i < n; i++)
      consume_char(&state, buffer[i]);
  }

  if(n < 0)
    return -1;
  finish_token(&state);
  return 0;
}

int
main(int argc, char *argv[])
{
  int fd;
  int i;

  if(argc < 2){
    fprintf(2, "usage: sixfive file...\n");
    exit(1);
  }

  for(i = 1; i < argc; i++){
    fd = open(argv[i], O_RDONLY);
    if(fd < 0){
      fprintf(2, "sixfive: cannot open %s\n", argv[i]);
      exit(1);
    }

    if(scan_file(fd) < 0){
      fprintf(2, "sixfive: cannot read %s\n", argv[i]);
      close(fd);
      exit(1);
    }

    if(close(fd) < 0){
      fprintf(2, "sixfive: cannot close %s\n", argv[i]);
      exit(1);
    }
  }

  exit(0);
}