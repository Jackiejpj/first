#define SB_READONLY 1
#define SB_FILE_RO  2
#define SB_HIDE     4
#define SB_BIT(n) (1ULL << SYS_##n)
#define SB_NETWORK (SB_BIT(bind) | SB_BIT(unbind) | SB_BIT(send) | SB_BIT(recv))
#define SB_NAMESPACE (SB_BIT(unlink) | SB_BIT(link) | SB_BIT(symlink) | \
                      SB_BIT(mkdir) | SB_BIT(mknod))
#define SB_HISTORY 32
struct sbevent {
  uint64 sequence;
  int pid;
  char name[16];
  char call[20];
};
