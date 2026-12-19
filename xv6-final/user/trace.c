#include "kernel/param.h"
#include "kernel/types.h"
#include "user/user.h"

static void
usage(void)
{
    fprintf(2,"usage:trace mask command [args...]\n");
    exit(1);
}

int main(int argc, char *argv[])
{
    char *nargv[MAXARG];
    int i;
    unsigned long mask;
    if(argc < 3 || parsemask(argv[1], &mask) < 0)
        usage();

    if(argc -2 >= MAXARG)
        usage();

    if(trace(mask)<0){
        fprintf(2,"trace:trace system call failed\n");
        exit(1);
    }

    for(i = 2 ;i<argc;i++){
        nargv[i-2] = argv[i];
    }
    nargv[argc-2] = 0;

    exec(nargv[0],nargv);
    fprintf(2,"trace:exec %s failed\n",nargv[0]);
    exit(1);
}