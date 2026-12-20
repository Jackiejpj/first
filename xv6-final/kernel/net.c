#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "net.h"

#define PORTS 32
#define DEPTH 16
#define MAXDATA 1472
static uint8 local_mac[] = {0x52,0x54,0,0x12,0x34,0x56};
static uint8 host_mac[] = {0x52,0x55,0x0a,0,2,2};
static uint32 local_ip = MAKE_IP_ADDR(10,0,2,15);
static struct spinlock lock;
struct packet { uint32 src; uint16 sport, len; char data[MAXDATA]; };
struct endpoint {
  int port, owner, head, count;
  struct packet *q[DEPTH];
};
static struct endpoint ports[PORTS];

void netinit(void) { initlock(&lock,"udp"); }

// 以下查找与回收均在持锁时进行。0 表示空槽。
static struct endpoint *
lookup(int port)
{
  for(int i=0;i<PORTS;i++)
    if(ports[i].port==port) return &ports[i];
  return 0;
}

static void
clearport(struct endpoint *e)
{
  while(e->count){
    kfree(e->q[e->head]);
    e->head=(e->head+1)%DEPTH;
    e->count--;
  }
  memset(e,0,sizeof(*e));
  wakeup(e);
}

void
netexit(int pid)
{
  acquire(&lock);
  for(int i=0;i<PORTS;i++)
    if(ports[i].owner==pid) clearport(&ports[i]);
  release(&lock);
}

uint64
sys_bind(void)
{
  int port;
  argint(0,&port);
  if(port<1 || port>65535) return -1;
  acquire(&lock);
  struct endpoint *e=lookup(0);
  if(!e || lookup(port)){
    release(&lock);
    return -1;
  }
  e->owner=myproc()->pid;
  e->port=port;
  release(&lock);
  return 0;
}

uint64
sys_unbind(void)
{
  int port;
  argint(0,&port);
  acquire(&lock);
  struct endpoint *e=lookup(port);
  if(!e || e->owner!=myproc()->pid){
    release(&lock);
    return -1;
  }
  clearport(e);
  release(&lock);
  return 0;
}

uint64
sys_recv(void)
{
  int port,max;
  uint64 src,sport,buf;
  argint(0,&port);
  argaddr(1,&src);
  argaddr(2,&sport);
  argaddr(3,&buf);
  argint(4,&max);
  if(max<0) return -1;
  struct proc *p=myproc();
  acquire(&lock);
  struct endpoint *e=lookup(port);
  // sleep 原子地交接锁，唤醒后重新检查条件。
  for(;;){
    if(!e || e->port!=port || e->owner!=p->pid || killed(p)){
      release(&lock);
      return -1;
    }
    if(e->count) break;
    sleep(e,&lock);
  }
  struct packet *pkt=e->q[e->head];
  e->q[e->head]=0;
  e->head=(e->head+1)%DEPTH;
  e->count--;
  release(&lock);
  int n=pkt->len<max ? pkt->len : max;
  if(copyout(p->pagetable,src,(char*)&pkt->src,4)<0 ||
     copyout(p->pagetable,sport,(char*)&pkt->sport,2)<0 ||
     (n && copyout(p->pagetable,buf,pkt->data,n)<0))
    n=-1;
  kfree(pkt);
  return n;
}

// 按网络字节序求和，支持未对齐的 IPv4 头和奇数字节负载。
static uint32
sum16(const uint8 *p,int n,uint32 sum)
{
  while(n>=2){
    sum+=((uint)p[0]<<8)+p[1];
    p+=2;
    n-=2;
  }
  if(n) sum+=(uint)p[0]<<8;
  while(sum>>16) sum=(sum&65535)+(sum>>16);
  return sum;
}

uint64
sys_send(void)
{
  int sport,dst,dport,len;
  uint64 addr;
  argint(0,&sport);
  argint(1,&dst);
  argint(2,&dport);
  argaddr(3,&addr);
  argint(4,&len);
  if(sport<1 || sport>65535 || dport<1 || dport>65535 || len<0 || len>MAXDATA)
    return -1;
  char *b=kalloc();
  if(!b) return -1;
  memset(b,0,42);
  struct eth *eth=(void*)b;
  struct ip *ip=(void*)(b+14);
  struct udp *u=(void*)(b+34);
  memmove(eth->dhost,host_mac,6);
  memmove(eth->shost,local_mac,6);
  eth->type=htons(ETHTYPE_IP);
  ip->ip_vhl=0x45;
  ip->ip_len=htons(28+len);
  ip->ip_ttl=64;
  ip->ip_p=IPPROTO_UDP;
  ip->ip_src=htonl(local_ip);
  ip->ip_dst=htonl(dst);
  ip->ip_sum=htons(~sum16((uint8*)ip,20,0));
  u->sport=htons(sport);
  u->dport=htons(dport);
  u->ulen=htons(8+len);
  int rc=-1;
  if(!len || copyin(myproc()->pagetable,b+42,addr,len)==0)
    rc=tulip_send(b,42+len);
  kfree(b);
  return rc;
}

static void
arp_reply(struct eth *eth,struct arp *a)
{
  if(ntohs(a->op)!=ARP_OP_REQUEST || ntohl(a->tip)!=local_ip ||
     ntohs(a->hrd)!=ARP_HRD_ETHER || ntohs(a->pro)!=ETHTYPE_IP ||
     a->hln!=6 || a->pln!=4) return;
  memmove(eth->dhost,eth->shost,6);
  memmove(eth->shost,local_mac,6);
  memmove(a->tha,a->sha,6);
  memmove(a->sha,local_mac,6);
  a->tip=a->sip;
  a->sip=htonl(local_ip);
  a->op=htons(ARP_OP_REPLY);
  tulip_send((char*)eth,42);
}

void
net_rx(char *b,int len)
{
  if(len<42) return;
  struct eth *eth=(void*)b;
  if(ntohs(eth->type)==ETHTYPE_ARP){
    arp_reply(eth,(void*)(b+14));
    return;
  }
  if(ntohs(eth->type)!=ETHTYPE_IP) return;
  struct ip *ip=(void*)(b+14);
  int h=(ip->ip_vhl&15)*4, total=ntohs(ip->ip_len);
  if((ip->ip_vhl>>4)!=4 || h<20 || total<h+8 || total>len-14 ||
     ntohl(ip->ip_dst)!=local_ip || ip->ip_p!=IPPROTO_UDP ||
     (ntohs(ip->ip_off)&0x3fff) || sum16((uint8*)ip,h,0)!=65535) return;
  struct udp *u=(void*)(b+14+h);
  int n=ntohs(u->ulen);
  if(n<8 || n>total-h || n>MAXDATA+8 || !u->dport) return;
  if(u->sum && sum16((uint8*)u,n,sum16((uint8*)ip+12,8,17+n))!=65535) return;
  acquire(&lock);
  struct endpoint *e=lookup(ntohs(u->dport));
  // 队满时丢弃新包，保留已排队的数据。
  if(e && e->count<DEPTH){
    struct packet *pkt=kalloc();
    if(pkt){
      pkt->src=ntohl(ip->ip_src);
      pkt->sport=ntohs(u->sport);
      pkt->len=n-8;
      memmove(pkt->data,u+1,pkt->len);
      e->q[(e->head+e->count)%DEPTH]=pkt;
      e->count++;
      wakeup(e);
    }
  }
  release(&lock);
}
