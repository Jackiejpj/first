#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fs.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static char* base_name(char *path){
    char* p;
    p = path + strlen(path);
    while(p > path && *(p-1)!='/')
        p--;
    return p;
}

static void run_cmd(char *cmd,char *path){
    int pid;
    char *args[3];

    pid = fork();
    if(pid < 0){
        fprintf(2,"find:fork failed\n");
        return;
    }
    if(pid == 0){
        args[0] = cmd;
        args[1] = path;
        args[2] = 0;

        exec(cmd,args);

        fprintf(2,"find:exec %s failed\n",cmd);
        exit(1);
    }
    wait(0);
}
static void find(char* path, char* target, char *cmd){
    char buf[512];
    char *p;
    int fd;
    struct dirent de;
    struct stat st;

    if((fd = open(path,O_RDONLY)) <0){
        fprintf(2,"find: cannot open %s\n",path);
        return;
    }

    if(fstat(fd,&st) < 0){
        fprintf(2,"find: cannot stst %s\n",path);
        close(fd);
        return;
    }

    if(strcmp(base_name(path),target) == 0){
        if(cmd == 0)
            printf("%s\n",path);
        else
            run_cmd(cmd,path);
    }

    if(st.type != T_DIR){
        close(fd);
        return;
    }

    if(strlen(path) +1+DIRSIZ+1 > sizeof(buf)){
        fprintf(2,"find:path too long\n");
        close(fd);
        return;
    }

    strcpy(buf,path);
    p = buf + strlen(buf);

    if(p == buf || *(p-1) != '/')
        *p++ = '/';

    while(read(fd,&de,sizeof(de)) == sizeof(de)){
        if(de.inum == 0){
            continue;
        }
        memmove(p,de.name,DIRSIZ);
        p[DIRSIZ] = '\0';
        if(strcmp(p,".") == 0 || strcmp(p,"..") == 0){
            continue;
        }
        find(buf,target,cmd);
    }
    close(fd);
}

int main(int argc, char* argv[]){
    char *cmd;
    if(argc != 3 && argc != 5){
        fprintf(2,"usage:find path name [-exec cmd]\n");
        exit(1);
    }
    if(argc == 5 && strcmp(argv[3], "-exec") != 0){
        fprintf(2, "usage: find path name [-exec cmd]\n");
        exit(1);
    }
    if(strlen(argv[2]) > DIRSIZ){
        fprintf(2,"find:name is too long\n");
        exit(1);
    }

    cmd = 0;
    if(argc == 5){
        cmd = argv[4];
    }
    find(argv[1],argv[2],cmd);
    exit(0);
}