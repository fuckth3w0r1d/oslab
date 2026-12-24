#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "net.h"

// xv6's ethernet MAC and IP addresses.
// these are determined by qemu.
static uint8 local_mac[ETHADDR_LEN] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static uint32 local_ip = MAKE_IP_ADDR(10, 0, 2, 15);

#include "rustnet.h"
#include "udp_recv.inc"
#include "neighbor.inc"
#include "tcp.inc"

void
net_rust_panic(void)
{
  panic("rustnet panic");
}

uint
net_rust_probe_mark(uint n)
{
  printk("rustnet c callback: %d\n", n);
  return n;
}

void
netinit(void)
{
  udp_queue_init();
  initlock(&tcplock, "tcp");
  initlock(&neighbors, "neighbors");
  printk("rustnet probe: %d\n", rustnet_probe(41));
}


//
// bind(int port)
// prepare to receive UDP packets address to the port,
// i.e. allocate any queues &c needed.
//
uint64
sys_bind(void)
{
  int port;
  argint(0, &port);
  return udp_queue_bind(port);
}

//
// unbind(int port)
// release any resources previously created by bind(port);
// from now on UDP packets addressed to port should be dropped.
//
uint64
sys_unbind(void)
{
  int port;
  argint(0, &port);
  return udp_queue_unbind(port);
}

//
// recv(int dport, int *src, short *sport, char *buf, int maxlen)
// if there's a received UDP packet already queued that was
// addressed to dport, then return it.
// otherwise wait for such a packet.
//
// sets *src to the IP source address.
// sets *sport to the UDP source port.
// copies up to maxlen bytes of UDP payload to buf.
// returns the number of bytes copied,
// and -1 if there was an error.
//
// dport, *src, and *sport are host byte order.
// bind(dport) must previously have been called.
//
uint64
sys_recv(void)
{
  int port, cap;
  uint64 src, sport, buf;
  argint(0, &port);
  argaddr(1, &src);
  argaddr(2, &sport);
  argaddr(3, &buf);
  argint(4, &cap);
  return udp_queue_recv(port, src, sport, buf, cap);
}

// send(int sport, int dst, int dport, char *buf, int len)
//
uint64
sys_send(void)
{
  struct proc *p = myproc();
  int sport;
  int dst;
  int dport;
  uint64 bufaddr;
  int len;

  argint(0, &sport);
  argint(1, &dst);
  argint(2, &dport);
  argaddr(3, &bufaddr);
  argint(4, &len);

  if (len < 0 || len > 1472 || (uint)sport > 65535 || (uint)dport > 65535)
    return -1;
  int total = len + sizeof(struct eth) + sizeof(struct ip) + sizeof(struct udp);
  if(total > PGSIZE)
    return -1;

  char *buf = kalloc();
  if(buf == 0){
    printk("sys_send: kalloc failed\n");
    return -1;
  }
  memset(buf, 0, PGSIZE);

  struct eth *eth = (struct eth *) buf;
  if (resolve(dst, eth->dhost) < 0) {
    kfree(buf);
    return -1;
  }
  memmove(eth->shost, local_mac, ETHADDR_LEN);
  eth->type = htons(ETHTYPE_IP);

  struct ip *ip = (struct ip *)(eth + 1);
  ip->ip_vhl = 0x45; // version 4, header length 4*5
  ip->ip_tos = 0;
  ip->ip_len = htons(sizeof(struct ip) + sizeof(struct udp) + len);
  ip->ip_id = 0;
  ip->ip_off = 0;
  ip->ip_ttl = 100;
  ip->ip_p = IPPROTO_UDP;
  ip->ip_src = htonl(local_ip);
  ip->ip_dst = htonl(dst);
  ip->ip_sum = htons(rustnet_checksum((uchar *)ip, sizeof(*ip)));

  struct udp *udp = (struct udp *)(ip + 1);
  udp->sport = htons(sport);
  udp->dport = htons(dport);
  udp->ulen = htons(len + sizeof(struct udp));

  char *payload = (char *)(udp + 1);
  if(copyin(p->pagetable, p->sz, payload, bufaddr, len) < 0){
    kfree(buf);
    printk("send: copyin failed\n");
    return -1;
  }

  udp->sum = htons(rustnet_udp_sum((uchar *)buf, total));
  return tulip_xmit(buf, total);
}

// One exit owns the original DMA page. Helpers borrow it during this call.
void
net_rx(char *buf, int len)
{
  struct eth *e = (struct eth *)buf;
  if (len >= 14 && (!memcmp(e->dhost, local_mac, 6) ||
      !memcmp(e->dhost, "\xff\xff\xff\xff\xff\xff", 6))) {
    if (ntohs(e->type) == ETHTYPE_ARP) {
      arp_input((uchar *)buf, len);
    } else if (ntohs(e->type) == ETHTYPE_IP && len >= 34 &&
               !memcmp(e->dhost, local_mac, 6)) {
      static int first = 1;
      if (first) {
        printk("ip_rx: received an IP packet\n");
        first = 0;
      }
      uint dst;
      memmove(&dst, buf + 30, sizeof(dst));
      if (ntohl(dst) == local_ip) {
        if (buf[23] == IPPROTO_UDP)
          udp_queue_input(buf, len);
        else if (buf[23] == IPPROTO_ICMP)
          icmp_input((uchar *)buf, len);
        else if (buf[23] == IPPROTO_TCP)
          tcp_input((uchar *)buf, len);
      }
    }
  }
  kfree(buf);
}

uint64
sys_netctl(void)
{
  int op, addr, seq;
  argint(0, &op);
  argint(1, &addr);
  argint(2, &seq);
  if (op == 1)
    return ping_once(addr, seq);
  if (op == 2) {
    uint now = net_ticks();
    acquire(&neighbors);
    find_neighbor(local_ip, now); // expire stale entries
    printk("arp hits=%d misses=%d evictions=%d ttl=%d ticks\n", hits, misses, evictions, ARP_AGE);
    for (int i = 0; i < ARP_SLOTS; i++) {
      struct neighbor *n = cache + i;
      if (!n->ip) continue;
      uchar *m = n->mac;
      printk("%d.%d.%d.%d  %x:%x:%x:%x:%x:%x  age=%d\n",
             n->ip >> 24, (n->ip >> 16) & 255, (n->ip >> 8) & 255, n->ip & 255,
             m[0],m[1],m[2],m[3],m[4],m[5],now - n->learned);
    }
    release(&neighbors);
  } else if (op == 3) {
    tulip_stats();
    tcp_stats();
    acquire(&udp_queue_lock);
    printk("udp queued=%d full=%d unbound=%d invalid=%d\n",
           udp_pages, udp_full, udp_unbound, udp_bad);
    for (int i = 0; i < UDP_QUEUE_PORTS; i++)
      if (udp_ports[i].used)
        printk("udp port=%d queue=%d\n", udp_ports[i].port, udp_ports[i].count);
    release(&udp_queue_lock);
  } else if (op == 4) {
    tulip_stats();
    printk("tulip0 10.0.2.15/24 mac 52:54:00:12:34:56 via 10.0.2.2\n");
  } else return -1;
  return 0;
}
