#include "kernel/types.h"
#include "user/user.h"

static void check(int ok, char *why)
{
  if(!ok){
    printf("udpcheck: FAIL %s\n",why);
    exit(1);
  }
}

int main(void)
{
  uint32 src;
  uint16 sport;
  char b[16];
  check(bind(2000)==0 && bind(2001)==0,"bind");
  check(bind(2000)<0 && bind(65536)<0,"duplicate/range");
  check(recv(2002,&src,&sport,b,16)<0,"unbound");
  printf("udpcheck: READY - run python3 udp_host.py in Ubuntu\n");
  // 先等 2000，2001 的报文应在自己的队列中保留。
  for(int i=0;i<4;i++){
    int port=i==3 ? 2001 : 2000;
    int n=recv(port,&src,&sport,b,sizeof b);
    check(n==1 && b[0]=="ABCD"[i],"FIFO or port");
    printf("recv port=%d data=%c sport=%d\n",port,b[0],sport);
    check(send(port,src,sport,b,n)==0,"echo");
  }
  check(unbind(2000)==0 && unbind(2001)==0,"unbind");
  check(bind(2000)==0 && unbind(2000)==0,"rebind");
  printf("udpcheck: PASS\n");
  exit(0);
}
