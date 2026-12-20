#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "defs.h"

// QEMU DEC 21143，xv6 内核 RAM 使用恒等映射，DMA 地址等于物理地址。
#define CSR(n) (*(volatile uint32 *)(0x40000000UL + 8*(n)))
#define OWN (1U<<31)
#define END (1U<<25)
#define RI (1U<<6)
#define RU (1U<<7)
#define N 32
#define CAP 1536
struct desc { volatile uint32 status; uint32 ctl, buf, next; };
static struct desc tx[N] __attribute__((aligned(16)));
static struct desc rx[N] __attribute__((aligned(16)));
static char tbuf[N][CAP] __attribute__((aligned(16)));
static char rbuf[N][CAP] __attribute__((aligned(16)));
static struct spinlock txlock;
static int ti, ri, ready;

static inline void fenceio(void) { asm volatile("fence iorw, iorw" ::: "memory"); }

void
tulipinit(void)
{
  initlock(&txlock,"tulip");
  // 总线 0，设备 4，功能 0。BAR1 用于内存映射，启用总线主控。
  volatile uint32 *cfg = (volatile uint32 *)(0x30000000UL + (4<<15));
  if(cfg[0] != 0x00191011U){
    printf("tulip: absent or unknown PCI id=%x (use make qemu-net)\n",cfg[0]);
    return;
  }
  cfg[5] = 0x40000000;
  fenceio();
  cfg[1] = 6;
  fenceio();
  CSR(0) = 1;
  fenceio();
  CSR(0) = 0;
  CSR(7) = 0;
  CSR(6) = 0;
  for(int i=0;i<N;i++){
    tx[i].buf = (uint64)tbuf[i];
    rx[i].buf = (uint64)rbuf[i];
    rx[i].ctl = CAP | (i==N-1 ? END : 0);
    rx[i].status = OWN;
  }
  fenceio();
  CSR(3) = (uint64)rx;
  CSR(4) = (uint64)tx;
  CSR(5) = 0x1ffff;
  ready = 1;
  fenceio();
  CSR(7) = RI | RU | (1U<<16) | (1U<<15);
  CSR(6) = (1U<<13) | (1U<<6) | 2; // 启动发送、混杂接收，协议层过滤目的地址
  fenceio();
  CSR(2) = 1;
  printf("tulip: ready irq=32 tx=32 rx=32\n");
}

int
tulip_send(char *buf, int len)
{
  if(!ready || len<=0 || len>1514)
    return -1;
  acquire(&txlock);
  struct desc *d = &tx[ti];
  if(d->status & OWN){
    release(&txlock);
    return -1;
  }
  fenceio();
  memmove(tbuf[ti],buf,len);
  if(len<60){
    memset(tbuf[ti]+len,0,60-len);
    len=60;
  }
  d->ctl = (1U<<30) | (1U<<29) | (ti==N-1 ? END : 0) | len;
  fenceio();
  d->status = OWN;
  ti = (ti+1)%N;
  fenceio();
  CSR(1) = 1;
  fenceio();
  release(&txlock);
  return 0;
}

void
tulipintr(void)
{
  if(!ready) return;
  CSR(5) = CSR(5) & 0x1ffff;
  fenceio();
  for(int i=0;i<N;i++){
    uint32 s = rx[ri].status;
    if(s & OWN) break;
    fenceio();
    int len = (s>>16)&0x3fff;
    // 一帧占一个描述符，长度包含 4 字节 FCS。上层在归还前复制数据。
    if((s & 0x8300)==0x300 && len>=18 && len<=CAP)
      net_rx(rbuf[ri],len-4);
    fenceio();
    rx[ri].status = OWN;
    ri = (ri+1)%N;
  }
  fenceio();
  CSR(2)=1;
}
