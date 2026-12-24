/* Include in kernel/net.c after xv6 headers.  Borrow the incoming frame. */
#define UDP_QUEUE_PORTS 64
#define UDP_QUEUE_DEPTH 16

struct udp_queue_packet {
  char *data;
  uint len;
  uint src;
  ushort sport;
};

struct udp_queue_port {
  int used;
  ushort port;
  uint64 gen;
  uint head, tail, count;
  struct udp_queue_packet q[UDP_QUEUE_DEPTH];
};

static struct spinlock udp_queue_lock;
static struct udp_queue_port udp_ports[UDP_QUEUE_PORTS];

static void
udp_queue_init(void)
{
  initlock(&udp_queue_lock, "udp");
  memset(udp_ports, 0, sizeof(udp_ports));
}

static uint udp_full, udp_unbound, udp_bad, udp_pages;

/* caller holds udp_queue_lock */
static struct udp_queue_port *
udp_port_lookup(ushort port)
{
  for (int i = 0; i < UDP_QUEUE_PORTS; i++)
    if (udp_ports[i].used && udp_ports[i].port == port)
      return &udp_ports[i];
  return 0;
}

static int
udp_queue_bind(int port)
{
  if (port < 0 || port > 65535)
    return -1;

  acquire(&udp_queue_lock);
  // idempotent bind; no queue reset and no ownership change
  if (udp_port_lookup((ushort)port)) {
    release(&udp_queue_lock);
    return 0;
  }
  for (int i = 0; i < UDP_QUEUE_PORTS; i++) {
    struct udp_queue_port *p = &udp_ports[i];
    if (!p->used) {
      p->used = 1;
      p->port = (ushort)port;
      p->gen++;
      p->head = p->tail = p->count = 0;
      release(&udp_queue_lock);
      return 0;
    }
  }
  release(&udp_queue_lock);
  return -1;
}

static int
udp_queue_unbind(int port)
{
  if (port < 0 || port > 65535)
    return -1;

  acquire(&udp_queue_lock);
  struct udp_queue_port *p = udp_port_lookup((ushort)port);
  if (p) {
    while (p->count) {
      struct udp_queue_packet *pkt = &p->q[p->head];
      kfree(pkt->data);
      pkt->data = 0;
      p->head = (p->head + 1) % UDP_QUEUE_DEPTH;
      p->count--;
      udp_pages--;
    }
    p->used = 0;
    p->gen++;
    p->head = p->tail = 0;
    wakeup(p);
  }
  release(&udp_queue_lock);
  return 0;
}

/*
 * frame belongs to existing net_rx/ip_rx path; never free it here.
 * Only the copied payload page belongs to the queue.
 */
static void
udp_queue_input(const char *frame, int len)
{
  struct rustnet_udp_meta m;
  if (len < 0 || rustnet_udp_parse((const uchar *)frame, len, &m) < 0 ||
      m.offset > (uint)len || m.len > (uint)len - m.offset || m.len > PGSIZE) {
    acquire(&udp_queue_lock);
    udp_bad++;
    release(&udp_queue_lock);
    return;
  }
  acquire(&udp_queue_lock);
  struct udp_queue_port *p = udp_port_lookup(m.dport);
  if (!p || p->count == UDP_QUEUE_DEPTH) {
    if (p) udp_full++;
    else udp_unbound++;
    release(&udp_queue_lock);
    return;
  }

  // bounded allocation: at most 16 pages per bound port.
  char *page = kalloc();
  if (!page) {
    release(&udp_queue_lock);
    return;
  }

  struct udp_queue_packet *pkt = &p->q[p->tail];
  pkt->data = page;
  pkt->len = m.len;
  pkt->src = m.src;
  pkt->sport = m.sport;
  memmove(page, frame + m.offset, m.len);
  udp_pages++;
  p->tail = (p->tail + 1) % UDP_QUEUE_DEPTH;
  p->count++;
  wakeup(p);
  release(&udp_queue_lock);
}

/*
 * addresses below are USER addresses.  cap=0 consumes a datagram and
 * returns 0 after copying its source address/port.
 */
static int
udp_queue_recv(int port, uint64 srcaddr, uint64 sportaddr,
               uint64 bufaddr, int cap)
{
  if (port < 0 || port > 65535 || cap < 0)
    return -1;

  acquire(&udp_queue_lock);
  struct udp_queue_port *p = udp_port_lookup((ushort)port);
  if (!p) {
    release(&udp_queue_lock);
    return -1;
  }
  uint64 gen = p->gen;

  while (p->count == 0) {
    if (!p->used || p->gen != gen || killed(myproc())) {
      release(&udp_queue_lock);
      return -1;
    }
    sleep_prepare(p);
    release(&udp_queue_lock);
    // use the interruptible helper in proc.c provided in the guide.
    net_sleep_interruptible();
    acquire(&udp_queue_lock);
  }
  if (!p->used || p->gen != gen || killed(myproc())) {
    release(&udp_queue_lock);
    return -1;
  }

  struct udp_queue_packet pkt = p->q[p->head];
  p->q[p->head].data = 0;
  p->head = (p->head + 1) % UDP_QUEUE_DEPTH;
  p->count--;
  udp_pages--;
  release(&udp_queue_lock);

  uint n = pkt.len < (uint)cap ? pkt.len : (uint)cap;
  struct proc *pr = myproc();
  int ret = -1;
  if (copyout(pr->pagetable, pr->sz, srcaddr, (char *)&pkt.src, sizeof(pkt.src)) >= 0 &&
      copyout(pr->pagetable, pr->sz, sportaddr, (char *)&pkt.sport, sizeof(pkt.sport)) >= 0 &&
      (n == 0 || copyout(pr->pagetable, pr->sz, bufaddr, pkt.data, n) >= 0))
    ret = n;

  kfree(pkt.data);
  return ret;
}
