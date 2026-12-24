#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

typedef uint64_t uint64;
typedef unsigned char uchar;
typedef unsigned short ushort;
typedef unsigned int uint;
#define PGSIZE 4096
struct spinlock { int held; };
struct proc { uint64 *pagetable; uint64 sz; int killed; };
static struct proc proc;
static int pages, alloc_fail, received, lastlen;
static void *chan;
static int copy_fail;
static void panic(const char *s) { fprintf(stderr, "%s\n", s); abort(); }
static void initlock(struct spinlock *lk, const char *name) { (void)name; lk->held=0; }
static void acquire(struct spinlock *lk) { assert(!lk->held); lk->held=1; }
static void release(struct spinlock *lk) { assert(lk->held); lk->held=0; }
static char *kalloc(void) {
  if (alloc_fail) return 0;
  // simulate a DMA page in the lower 4GiB (x86_64 linux only)
  void *p=mmap(0,PGSIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
  if(p==MAP_FAILED) return 0;
  pages++;
  return p;
}
static void kfree(void *p) { assert(p); assert(munmap(p,PGSIZE)==0); pages--; }
static struct proc *myproc(void) { return &proc; }
static int killed(struct proc *p) { return p->killed; }
static void sleep_prepare(void *p) { chan=p; }
static void wakeup(void *p) { if(chan==p) chan=0; }
static void net_sleep_interruptible(void) { assert(!"mock does not implement process scheduling"); }
static int copyout(uint64 *pt, uint64 sz, uint64 addr, char *src, uint64 n) {
  (void)pt; (void)sz;
  if(copy_fail || !addr) return -1;
  memcpy((void*)addr,src,n);
  return 0;
}
static void net_rx(char *buf, int len) { received++; lastlen=len; kfree(buf); }

#include "../kernel/tulip_driver.inc"
#include "../kernel/rustnet.h"
#include "../kernel/udp_recv.inc"

static void packet(uchar *b, ushort port, uchar v) {
  memset(b,0,48);
  b[12]=8; b[14]=0x45; b[17]=31; b[23]=17;
  b[26]=10; b[28]=2; b[29]=2;
  b[34]=0x12; b[35]=0x34;
  b[36]=port>>8; b[37]=port;
  b[39]=11;
  b[42]=v; b[43]=0; b[44]=v+1;
  ushort sum=rustnet_checksum(b+14,20);
  b[24]=sum>>8; b[25]=sum;
}

static void udp_tests(void) {
  uchar b[48]; uint src; ushort sport; char out[8];
  udp_queue_init();
  packet(b,2000,1);
  udp_queue_input((char*)b,45);
  assert(pages==0);
  assert(udp_queue_bind(-1)==-1);
  assert(udp_queue_bind(2000)==0 && udp_queue_bind(2001)==0);
  for(int i=1;i<=17;i++){
    packet(b,2000,i);
    udp_queue_input((char*)b,45);
  }
  packet(b,2001,99);
  udp_queue_input((char*)b,45);
  assert(udp_port_lookup(2000)->count==16 && udp_port_lookup(2001)->count==1);
  assert(pages==17);
  assert(udp_queue_bind(2000)==0 && udp_port_lookup(2000)->count==16);
  assert(udp_queue_recv(2001,(uint64)&src,(uint64)&sport,(uint64)out,2)==2);
  assert(out[0]==99 && out[1]==0 && src==0x0a000202 && sport==0x1234);
  for(int i=1;i<=16;i++){
    assert(udp_queue_recv(2000,(uint64)&src,(uint64)&sport,(uint64)out,8)==3);
    assert(out[0]==i && out[1]==0 && out[2]==i+1);
  }
  assert(pages==0);
  packet(b,2000,18);
  udp_queue_input((char*)b,44); // truncated
  b[39]=7; udp_queue_input((char*)b,45); // invalid udp length
  packet(b,2000,18); b[20]=0x20; udp_queue_input((char*)b,45); // MF flag
  assert(pages==0);
  packet(b,2000,18); udp_queue_input((char*)b,45);
  copy_fail=1;
  assert(udp_queue_recv(2000,(uint64)&src,(uint64)&sport,(uint64)out,8)==-1);
  copy_fail=0;
  assert(pages==0);
  packet(b,2000,19); udp_queue_input((char*)b,45);
  assert(udp_queue_recv(2000,(uint64)&src,(uint64)&sport,(uint64)out,0)==0);
  packet(b,2000,20); udp_queue_input((char*)b,45);
  assert(udp_queue_unbind(2000)==0 && pages==0);
  assert(udp_queue_recv(2000,(uint64)&src,(uint64)&sport,(uint64)out,8)==-1);
  assert(udp_queue_unbind(2001)==0);
  puts("mock udp: fifo, full, isolation, truncation, bad lengths, unbind, copy failure: pass");
}

static uint regs[32];

static void nic_tests(void) {
  tulip_dma_init(regs);
  assert(pages==16);
  assert(tulip_rx_ring[15].control & TULIP_DMA_RER);
  for(int i=0;i<16;i++) {
    char *b=kalloc();
    assert(tulip_dma_xmit(b,45)==0);
  }
  assert(tulip_txnext==0 && pages==32);
  char *pending=kalloc();
  assert(tulip_dma_xmit(pending,45)==-1);
  kfree(pending);
  for(int i=0;i<16;i++) tulip_tx_ring[i].status=0;
  tulip_dma_intr();
  assert(pages==16);
  for(int round=0;round<2;round++){
    for(int i=0;i<16;i++) tulip_rx_ring[i].status=(49U<<16)|TULIP_DMA_RX_FS|TULIP_DMA_RX_LS;
    tulip_dma_intr();
  }
  assert(received==32 && lastlen==45 && tulip_rxnext==0 && pages==16);
  alloc_fail=1;
  char *old=tulip_rxbuf[0];
  tulip_rx_ring[0].status=(49U<<16)|TULIP_DMA_RX_FS|TULIP_DMA_RX_LS;
  tulip_dma_intr();
  assert(tulip_rxbuf[0]==old && (tulip_rx_ring[0].status&TULIP_DMA_OWN));
  assert(received==32 && pages==16);
  alloc_fail=0;
  for(int i=0;i<16;i++) kfree(tulip_rxbuf[i]);
  assert(pages==0);
  puts("mock nic: tx ring full, reclaim, rx ring wrap, fcs removal, alloc failure: pass");
}

int main(void) { udp_tests(); nic_tests(); return 0; }
