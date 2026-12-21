typedef unsigned long size_t;
typedef long int off_t;
#define SBRK_ERROR ((char *)-1)

struct stat;
struct sysinfo;
struct schedinfo;

// system calls
int fork(void);
int exit(int) __attribute__((noreturn));
int wait(int*);
int pipe(int*);
int write(int, const void*, int);
int read(int, void*, int);
int close(int);
int kill(int);
int exec(const char*, char**);
int open(const char*, int);
int mknod(const char*, short, short);
int unlink(const char*);
int fstat(int fd, struct stat*);
int link(const char*, const char*);
int mkdir(const char*);
int chdir(const char*);
int dup(int);
int getpid(void);
char* sys_sbrk(int,int);
int pause(int);
int uptime(void);
int trace(unsigned long);
int sysinfo(struct sysinfo *);
int interpose(unsigned long, const char*);
int sigalarm(int ticks, void (*handler)());
int sigreturn(void);
int schedinfo(struct schedinfo *);
int setpriority(int);
#ifdef LAB_LOCK
int statistics(void*, int);
int cpupin(int);
int rwlktest(void);
#endif
// ulib.c
int stat(const char*, struct stat*);
char* strcpy(char*, const char*);
void *memmove(void*, const void*, int);
char* strchr(const char*, char c);
int strcmp(const char*, const char*);
char* gets(char*, int max);
uint strlen(const char*);
void* memset(void*, int, uint);
int atoi(const char*);
int memcmp(const void *, const void *, uint);
void *memcpy(void *, const void *, uint);
char* sbrk(int);
char* sbrklazy(int);

// printf.c
void fprintf(int, const char*, ...) __attribute__ ((format (printf, 2, 3)));
void printf(const char*, ...) __attribute__ ((format (printf, 1, 2)));

// umalloc.c
void* malloc(uint);
void free(void*);
int symlink(const char *, const char *);
unsigned long pgpte(void *);
int kpgtbl(void);
int kptree(void);
int pgaccess(void *, int, unsigned long *);
int ugetpid(void);
int backtrace(void);
int parsemask(const char *, unsigned long *);
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t length);
int bind(int);
int unbind(int);
int send(int, unsigned int, int, const char *, int);
int recv(int, unsigned int *, unsigned short *, char *, int);
int setscheduler(int, int);

struct sbevent;
int sbpolicy(int, int, unsigned long);
int sbaudit(int, struct sbevent*);
