// IPv4 /24 and one default gateway on QEMU's user network.
// Only process context waits. RX callbacks just update state and return.
#define GATEWAY 0x0a000202U
#define ARP_AGE 300
#define ARP_SLOTS 8
static struct spinlock neighbors;
static struct neighbor {
  uint ip, learned;
  uchar mac[6];
} cache[ARP_SLOTS];
static uint hits, misses, evictions;
static struct {
  uint dst;
  ushort id, seq;
  int active, matched;
} echo;

static uint
net_ticks(void)
{
  acquire(&tickslock);
  uint now = ticks;
  release(&tickslock);
  return now;
}

static int
wait_tick(void)
{
  acquire(&tickslock);
  sleep_prepare(&ticks);
  release(&tickslock);
  net_sleep_interruptible();
  return killed(myproc()) ? -1 : 0;
}

static struct neighbor *
find_neighbor(uint ip, uint now)
{
  for (int i = 0; i < ARP_SLOTS; i++) {
    if ((int)(now - cache[i].learned) >= ARP_AGE)
      cache[i].ip = 0;
    if (cache[i].ip == ip)
      return &cache[i];
  }
  return 0;
}

static void
arp_input(uchar *f, int len)
{
  struct arp *a = (struct arp *)(f + 14);
  if (len < 42 || ntohs(a->hrd) != 1 || ntohs(a->pro) != ETHTYPE_IP ||
      a->hln != 6 || a->pln != 4 || ntohl(a->tip) != local_ip ||
      (f[6] & 1) || memcmp(a->sha, f + 6, 6) ||
      (a->op != htons(1) && a->op != htons(2)) ||
      (a->op == htons(2) && memcmp(a->tha, local_mac, 6)))
    return;
  uint sender = ntohl(a->sip);
  if ((sender >> 8) != (local_ip >> 8) || sender == local_ip ||
      (sender & 255) == 0 || (sender & 255) == 255)
    return;
  static int first = 1;
  if (first) {
    printk("arp_rx: received an ARP packet\n");
    first = 0;
  }
  uint now = net_ticks();
  acquire(&neighbors);
  struct neighbor *n = find_neighbor(sender, now);
  if (!n) {
    n = cache;
    for (int i = 0; i < ARP_SLOTS; i++) {
      if (!cache[i].ip) {
        n = &cache[i];
        break;
      }
      if (now - cache[i].learned >= now - n->learned)
        n = &cache[i];
    }
    evictions += n->ip != 0;
  }
  n->ip = sender;
  n->learned = now;
  memmove(n->mac, a->sha, 6);
  release(&neighbors);
  if (a->op == htons(1)) {
    char *tx = kalloc();
    if (!tx) return;
    int size = rustnet_arp_reply(f, len, local_ip, local_mac, (uchar *)tx, PGSIZE);
    if (size < 0) kfree(tx);
    else tulip_xmit(tx, size);
  }
}

static int
resolve(uint dst, uchar *mac)
{
  uint ip = (dst >> 8) == (local_ip >> 8) ? dst : GATEWAY;
  if (!ip || ip == local_ip) return -1;
  for (int tick = 0; tick <= 9; tick++) {
    uint now = net_ticks();
    acquire(&neighbors);
    struct neighbor *n = find_neighbor(ip, now);
    if (n) memmove(mac, n->mac, 6);
    if (!tick) {
      if (n) hits++;
      else misses++;
    }
    release(&neighbors);
    if (n) return 0;
    if (tick == 9) break;
    if (tick % 3 == 0) {
      char *tx = kalloc();
      if (!tx) return -1;
      memset(tx, 0, 42);
      struct eth *e = (struct eth *)tx;
      memset(e->dhost, 255, 6);
      memmove(e->shost, local_mac, 6);
      e->type = htons(ETHTYPE_ARP);
      struct arp *a = (struct arp *)(tx + 14);
      a->hrd = htons(1);
      a->pro = htons(ETHTYPE_IP);
      a->hln = 6;
      a->pln = 4;
      a->op = htons(1);
      memmove(a->sha, local_mac, 6);
      a->sip = htonl(local_ip);
      a->tip = htonl(ip);
      tulip_xmit(tx, 42);
    }
    if (wait_tick() < 0) return -1;
  }
  return -1;
}

static void
icmp_input(uchar *f, int len)
{
  acquire(&neighbors);
  if (echo.active && rustnet_echo_match(f, len, echo.dst, local_ip, echo.id, echo.seq)) {
    echo.matched = 1;
    release(&neighbors);
    return;
  }
  release(&neighbors);
  char *tx = kalloc();
  if (!tx) return;
  int size = rustnet_icmp_reply(f, len, local_ip, (uchar *)tx, PGSIZE);
  if (size < 0) kfree(tx);
  else tulip_xmit(tx, size);
}

static int
ping_once(uint dst, ushort seq)
{
  uchar mac[6];
  if (resolve(dst, mac) < 0) return -1;
  char *tx = kalloc();
  if (!tx) return -1;
  ushort id = myproc()->pid;
  memset(tx, 0, 45);
  struct eth *e = (struct eth *)tx;
  memmove(e->dhost, mac, 6);
  memmove(e->shost, local_mac, 6);
  e->type = htons(ETHTYPE_IP);
  struct ip *ip = (struct ip *)(tx + 14);
  ip->ip_vhl = 0x45;
  ip->ip_len = htons(31);
  ip->ip_ttl = 64;
  ip->ip_p = IPPROTO_ICMP;
  ip->ip_src = htonl(local_ip);
  ip->ip_dst = htonl(dst);
  ip->ip_sum = htons(rustnet_checksum((uchar *)ip, 20));
  ushort *p = (ushort *)(tx + 34);
  p[0] = htons(8 << 8);
  p[2] = htons(id);
  p[3] = htons(seq);
  memmove(tx + 42, "abc", 3);
  p[1] = htons(rustnet_checksum((uchar *)p, 11));
  acquire(&neighbors);
  if (echo.active) {
    release(&neighbors);
    kfree(tx);
    return -1;
  }
  echo.active = 1;
  echo.dst = dst;
  echo.id = id;
  echo.seq = seq;
  echo.matched = 0;
  release(&neighbors);
  if (tulip_xmit(tx, 45) == 0) {
    for (int i = 0; i < 10; i++) {
      if (wait_tick() < 0) break;
      acquire(&neighbors);
      int done = echo.matched;
      release(&neighbors);
      if (done) break;
    }
  }
  acquire(&neighbors);
  int rc = echo.matched ? 0 : -1;
  echo.active = 0;
  release(&neighbors);
  return rc;
}
