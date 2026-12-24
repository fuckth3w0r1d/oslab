// Small IPv4 TCP stack. Only the owner pid can use a handle. All table
// accesses and the logical 10Hz clock are protected by tcplock.
#define NSOCK 48
#define RXMAX 2048
#define TCP_MSS 512
enum {
  TCP_UNUSED,
  CREATED,
  LISTEN,
  SYN_SENT,
  SYN_RCVD,
  OPEN,
  CLOSE_WAIT,
  FIN_WAIT1,
  FIN_WAIT2,
  CLOSING,
  LAST_ACK,
  TIME_WAIT,
  FAILED
};
enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };
enum { REPLY = 1, APPEND = 2, RESEND = 4, RELEASE = 8, CHANGED = 16 };
struct tcp_segment {
  uint src, seq, ack, offset, len, flags, window, mss;
  ushort sport, dport;
};
struct tcp_state {
  uint state, una, nxt, rcv, window, mss;
};
_Static_assert(sizeof(struct tcp_segment) == 36 &&
                   sizeof(struct tcp_state) == 24,
               "Rust TCP ABI");
extern int rust_tcp_parse(const uchar *, uint, uint, struct tcp_segment *);
extern ushort rust_tcp_sum(const uchar *, uint);
extern uint rust_tcp_step(struct tcp_state *, const struct tcp_segment *, uint);
extern uint rust_tcp_timer(uint, uint, uint);

struct sock {
  struct tcp_state s;
  int owner, handle, parent;
  uint peer, sent, retries, retrans, changed, used, txlen, flags;
  ushort local, remote;
  uchar mac[6];
  char tx[TCP_MSS], rx[RXMAX];
};
struct tcp_header {
  ushort src, dst;
  uint seq, ack;
  uchar offset, flags;
  ushort window, sum, urg;
} __attribute__((packed));
static struct sock sockets[NSOCK];
static struct spinlock tcplock;
static uint nowtcp, serial, total_retx, invalid_tcp, tcp_fail, tcp_full;
static ushort ephemeral = 49152;

static struct sock *
new_socket(int pid) {
  for (int i = 0; i < NSOCK; i++) {
    struct sock *c = &sockets[i];
    if (c->s.state)
      continue;
    memset(c, 0, sizeof(*c));
    c->owner = pid;
    c->s.state = CREATED;
    serial = (serial + 1) & 0xffffff;
    c->handle = (serial + 1) * NSOCK + i;
    c->s.una = c->s.nxt = serial * 65537U + nowtcp * 251U;
    c->s.mss = TCP_MSS;
    c->changed = nowtcp;
    return c;
  }
  tcp_full++;
  return 0;
}

static struct sock *
owned(int h) {
  if (h <= 0)
    return 0;
  struct sock *c = &sockets[h % NSOCK];
  return c->handle == h && c->owner == myproc()->pid && !c->parent ? c : 0;
}

static int
port_free(ushort port) {
  for (int i = 0; i < NSOCK; i++)
    if (sockets[i].s.state && sockets[i].local == port &&
        sockets[i].s.state != TIME_WAIT)
      return 0;
  return port != 0;
}

// No ARP, sleep, or user copy in interrupt context. Cache the MAC from
// the peer SYN for passive opens, or resolve it before an active open.
static void
emit(struct sock *c, uint flags, uint seq, uint n) {
  char *buf = kalloc();
  if (!buf)
    return;
  int hlen = (flags & SYN) ? 24 : 20;
  int len = 34 + hlen + n;
  memset(buf, 0, len);
  struct eth *e = (struct eth *)buf;
  memmove(e->dhost, c->mac, 6);
  memmove(e->shost, local_mac, 6);
  e->type = htons(ETHTYPE_IP);
  struct ip *ip = (struct ip *)(buf + 14);
  ip->ip_vhl = 0x45;
  ip->ip_len = htons(len - 14);
  ip->ip_ttl = 64;
  ip->ip_p = IPPROTO_TCP;
  ip->ip_src = htonl(local_ip);
  ip->ip_dst = htonl(c->peer);
  ip->ip_sum = htons(rustnet_checksum((uchar *)ip, 20));
  struct tcp_header *t = (struct tcp_header *)(buf + 34);
  t->src = htons(c->local);
  t->dst = htons(c->remote);
  t->seq = htonl(seq);
  if (flags & ACK)
    t->ack = htonl(c->s.rcv);
  t->offset = hlen << 2;
  t->flags = flags;
  t->window = htons(RXMAX - c->used);
  if (flags & SYN)
    memmove(buf + 54, "\x02\x04\x02\x00", 4);
  if (n)
    memmove(buf + 34 + hlen, c->tx, n);
  t->sum = htons(rust_tcp_sum((uchar *)buf, len));
  tulip_xmit(buf, len);
}

static void
transmit(struct sock *c, uint flags, uint n) {
  c->sent = nowtcp;
  c->flags = flags;
  c->txlen = n;
  c->retries = 0;
  c->s.nxt += n + !!(flags & (SYN | FIN));
  emit(c, flags, c->s.una, n);
}

static void
forget(struct sock *c) {
  wakeup(c);
  memset(c, 0, sizeof(*c));
}

static void
failed(struct sock *c) {
  tcp_fail++;
  if (c->parent || !c->owner)
    forget(c);
  else {
    c->s.state = FAILED;
    c->txlen = c->used = 0;
    wakeup(c);
  }
}

static void
tcp_input(uchar *frame, int len) {
  struct tcp_segment p;
  int rc = rust_tcp_parse(frame, len, local_ip, &p);
  acquire(&tcplock);
  if (rc < 0 || p.offset > (uint)len || p.len > (uint)len - p.offset) {
    invalid_tcp++;
    goto out;
  }
  struct sock *c = 0, *listener = 0;
  for (int i = 0; i < NSOCK; i++) {
    struct sock *v = &sockets[i];
    if (v->local != p.dport)
      continue;
    if (v->s.state == LISTEN)
      listener = v;
    if (v->s.state >= SYN_SENT && v->s.state < FAILED && v->peer == p.src &&
        v->remote == p.sport) {
      c = v;
      break;
    }
  }
  if (!c) {
    if (!listener || (p.flags & (SYN | ACK | RST | FIN)) != SYN)
      goto out;
    c = new_socket(listener->owner);
    if (!c)
      goto out;
    c->parent = listener->handle;
    c->local = p.dport;
    c->remote = p.sport;
    c->peer = p.src;
    memmove(c->mac, frame + 6, 6);
    c->s.state = SYN_RCVD;
    c->s.rcv = p.seq + 1;
    c->s.window = p.window;
    c->s.mss = p.mss;
    transmit(c, SYN | ACK, 0);
    goto out;
  }
  uint old = c->s.state;
  uint action = rust_tcp_step(&c->s, &p, RXMAX - c->used);
  if (action & RELEASE) {
    forget(c);
    goto out;
  }
  if (c->s.state == FAILED) {
    failed(c);
    goto out;
  }
  if (old != c->s.state)
    c->changed = nowtcp;
  if (action & RESEND)
    emit(c, c->flags, c->s.una, c->txlen);
  if (action & APPEND) {
    memmove(c->rx + c->used, frame + p.offset, p.len);
    c->used += p.len;
  }
  if (action & REPLY)
    emit(c, ACK, c->s.nxt, 0);
  if (action & CHANGED) {
    if (c->s.una == c->s.nxt)
      c->txlen = 0;
    if (c->parent)
      wakeup(&sockets[c->parent % NSOCK]);
    wakeup(c);
  }
out:
  release(&tcplock);
}

void
tcp_tick(void) {
  acquire(&tcplock);
  nowtcp++;
  for (int i = 0; i < NSOCK; i++) {
    struct sock *c = &sockets[i];
    uint state = c->s.state;
    if (state < SYN_SENT || state == FAILED)
      continue;
    if (state == TIME_WAIT || state == FIN_WAIT2 ||
        (c->parent && state >= OPEN)) {
      if (nowtcp - c->changed >= (state == TIME_WAIT ? 20 : 100))
        forget(c);
      continue;
    }
    if (c->s.una != c->s.nxt) {
      uint a = rust_tcp_timer(nowtcp, c->sent, c->retries);
      if (a == RELEASE) {
        failed(c);
        continue;
      }
      if (a == RESEND) {
        c->sent = nowtcp;
        c->retries++;
        c->retrans++;
        total_retx++;
        emit(c, c->flags, c->s.una, c->txlen);
      }
    }
    // Periodic wake gives zero-window and idle reads a bounded wait.
    if (c->owner && !c->parent && nowtcp % 5 == 0)
      wakeup(c);
  }
  release(&tcplock);
}

// Register before dropping the condition lock, then check kill under p->lock.
static int
socket_wait(struct sock *c) {
  if (killed(myproc()))
    return -1;
  sleep_prepare(c);
  release(&tcplock);
  net_sleep_interruptible();
  acquire(&tcplock);
  return killed(myproc()) ? -1 : 0;
}

static void
dispose(struct sock *c) {
  if (c->s.state == LISTEN) {
    for (int i = 0; i < NSOCK; i++)
      if (sockets[i].parent == c->handle)
        forget(&sockets[i]);
  }
  if ((c->s.state == OPEN || c->s.state == CLOSE_WAIT) &&
      c->s.una == c->s.nxt) {
    c->owner = 0;
    c->s.state = c->s.state == OPEN ? FIN_WAIT1 : LAST_ACK;
    c->changed = nowtcp;
    transmit(c, FIN | ACK, 0);
  } else {
    if (c->s.state == OPEN || c->s.state == CLOSE_WAIT)
      emit(c, RST | ACK, c->s.nxt, 0);
    forget(c);
  }
}

void
tcp_exit(int pid) {
  acquire(&tcplock);
  for (int i = 0; i < NSOCK; i++)
    if (sockets[i].owner == pid && !sockets[i].parent)
      dispose(&sockets[i]);
  release(&tcplock);
}

uint64
sys_tcp_socket(void) {
  acquire(&tcplock);
  struct sock *c = new_socket(myproc()->pid);
  int h = c ? c->handle : -1;
  release(&tcplock);
  return h;
}

uint64
sys_tcp_bind(void) {
  int h, p, rc = -1;
  argint(0, &h);
  argint(1, &p);
  acquire(&tcplock);
  struct sock *c = owned(h);
  if (c && c->s.state == CREATED && !c->local && p > 0 && p <= 65535 &&
      port_free(p)) {
    c->local = p;
    rc = 0;
  }
  release(&tcplock);
  return rc;
}

uint64
sys_tcp_listen(void) {
  int h, rc = -1;
  argint(0, &h);
  acquire(&tcplock);
  struct sock *c = owned(h);
  if (c && c->s.state == CREATED && c->local) {
    c->s.state = LISTEN;
    rc = 0;
  }
  release(&tcplock);
  return rc;
}

uint64
sys_tcp_accept(void) {
  int h, rc = -1;
  argint(0, &h);
  acquire(&tcplock);
  struct sock *l = owned(h);
  while (l && l->s.state == LISTEN) {
    for (int i = 0; i < NSOCK; i++) {
      struct sock *c = &sockets[i];
      if (c->parent == h && (c->s.state == OPEN || c->s.state == CLOSE_WAIT)) {
        c->parent = 0;
        rc = c->handle;
        goto out;
      }
    }
    if (socket_wait(l) < 0)
      break;
  }
out:
  release(&tcplock);
  return rc;
}

uint64
sys_tcp_connect(void) {
  int h, dst, port, rc = -1;
  argint(0, &h);
  argint(1, &dst);
  argint(2, &port);
  acquire(&tcplock);
  struct sock *c = owned(h);
  if (!c || c->s.state != CREATED || port < 1 || port > 65535)
    goto out;
  release(&tcplock);
  uchar mac[6];
  if (resolve(dst, mac) < 0)
    return -1;
  acquire(&tcplock);
  if (!c->local) {
    while (!port_free(ephemeral))
      if (++ephemeral == 0)
        ephemeral = 49152;
    c->local = ephemeral;
    if (++ephemeral == 0)
      ephemeral = 49152;
  }
  for (int i = 0; i < NSOCK; i++) {
    struct sock *v = &sockets[i];
    if (v->s.state == TIME_WAIT && v->local == c->local &&
        v->peer == (uint)dst && v->remote == port)
      goto out;
  }
  c->peer = dst;
  c->remote = port;
  memmove(c->mac, mac, 6);
  c->s.state = SYN_SENT;
  transmit(c, SYN, 0);
  while (c->s.state == SYN_SENT)
    if (socket_wait(c) < 0)
      goto out;
  if (c->s.state == OPEN || c->s.state == CLOSE_WAIT)
    rc = 0;
out:
  release(&tcplock);
  return rc;
}

uint64
sys_tcp_send(void) {
  int h, len, done = 0;
  uint64 addr;
  argint(0, &h);
  argaddr(1, &addr);
  argint(2, &len);
  struct proc *p = myproc();
  acquire(&tcplock);
  struct sock *c = owned(h);
  if (!c || (c->s.state != OPEN && c->s.state != CLOSE_WAIT) || len < 0)
    goto fail;
  while (done < len) {
    uint start = nowtcp;
    while (!c->s.window && c->s.state != FAILED) {
      if (nowtcp - start >= 50 || socket_wait(c) < 0)
        goto fail;
    }
    if (c->s.state == FAILED)
      goto fail;
    uint n = len - done;
    if (n > c->s.mss)
      n = c->s.mss;
    if (n > c->s.window)
      n = c->s.window;
    if (copyin(p->pagetable, p->sz, c->tx, addr + done, n) < 0)
      goto fail;
    transmit(c, ACK | PSH, n);
    while (c->s.una != c->s.nxt) {
      if (c->s.state == FAILED || socket_wait(c) < 0)
        goto fail;
    }
    done += n;
  }
  release(&tcplock);
  return done;
fail:
  release(&tcplock);
  return done ? done : -1;
}

uint64
sys_tcp_recv(void) {
  int h, len, rc = -1;
  uint64 addr;
  argint(0, &h);
  argaddr(1, &addr);
  argint(2, &len);
  struct proc *p = myproc();
  acquire(&tcplock);
  struct sock *c = owned(h);
  uint start = nowtcp;
  if (!c || len <= 0)
    goto out;
  while (!c->used && c->s.state == OPEN) {
    if (nowtcp - start >= 100 || socket_wait(c) < 0)
      goto out;
  }
  if (c->s.state != OPEN && c->s.state != CLOSE_WAIT)
    goto out;
  if (!c->used) {
    rc = 0;
    goto out;
  }
  uint n = (uint)len < c->used ? (uint)len : c->used;
  if (copyout(p->pagetable, p->sz, addr, c->rx, n) < 0)
    goto out;
  c->used -= n;
  memmove(c->rx, c->rx + n, c->used);
  emit(c, ACK, c->s.nxt, 0);
  rc = n;
out:
  release(&tcplock);
  return rc;
}

uint64
sys_tcp_close(void) {
  int h;
  argint(0, &h);
  acquire(&tcplock);
  struct sock *c = owned(h);
  if (c)
    dispose(c);
  release(&tcplock);
  return c ? 0 : -1;
}

static void
tcp_stats(void) {
  static char *states[] = {
      "FREE",        "CREATED",    "LISTEN",    "SYN_SENT",  "SYN_RCVD",
      "ESTABLISHED", "CLOSE_WAIT", "FIN_WAIT1", "FIN_WAIT2", "CLOSING",
      "LAST_ACK",    "TIME_WAIT",  "FAILED"};
  acquire(&tcplock);
  int count = 0;
  for (int i = 0; i < NSOCK; i++) {
    struct sock *c = &sockets[i];
    if (!c->s.state)
      continue;
    count++;
    uint a = c->peer;
    printk("tcp 10.0.2.15:%d %d.%d.%d.%d:%d %s rx=%d tx=%d retry=%d\n",
           c->local, a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255,
           c->remote, states[c->s.state], c->used, c->txlen, c->retrans);
  }
  printk("tcp slots=%d/%d retries=%d failed=%d invalid=%d full=%d\n", count,
         NSOCK, total_retx, tcp_fail, invalid_tcp, tcp_full);
  release(&tcplock);
}
