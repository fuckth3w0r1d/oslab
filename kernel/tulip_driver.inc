/* Include in kernel/tulip.c after xv6 headers, not a separate .c file. */
#define TULIP_DMA_RING 16
#define TULIP_DMA_RX_CAP 1536
#define TULIP_DMA_OWN (1U << 31)

/* csr5/csr7 */
#define TULIP_DMA_TI  (1U << 0)
#define TULIP_DMA_RI  (1U << 6)
#define TULIP_DMA_RU  (1U << 7)
#define TULIP_DMA_AIS (1U << 15)
#define TULIP_DMA_NIS (1U << 16)

/* csr6 */
#define TULIP_DMA_SR (1U << 1)
#define TULIP_DMA_PR (1U << 6)
#define TULIP_DMA_ST (1U << 13)
#define TULIP_DMA_MBO (1U << 25)

/* receive descriptor */
#define TULIP_DMA_RER (1U << 25)
#define TULIP_DMA_RX_FS (1U << 9)
#define TULIP_DMA_RX_LS (1U << 8)
#define TULIP_DMA_RX_ES (1U << 15)

/* transmit descriptor */
#define TULIP_DMA_TER (1U << 25)
#define TULIP_DMA_TX_FS (1U << 29)
#define TULIP_DMA_TX_LS (1U << 30)
#define TULIP_DMA_TX_IC (1U << 31)

struct tulip_dma_desc {
  uint status;
  uint control;
  uint addr1;
  uint addr2;
};

static volatile struct tulip_dma_desc tulip_tx_ring[TULIP_DMA_RING] __attribute__((aligned(16)));
static volatile struct tulip_dma_desc tulip_rx_ring[TULIP_DMA_RING] __attribute__((aligned(16)));
static char *tulip_txbuf[TULIP_DMA_RING];
static char *tulip_rxbuf[TULIP_DMA_RING];
static uint tulip_txnext, tulip_rxnext;
static uint tx_count, tx_done, tx_full, rx_count, rx_drop;
static volatile uint *tulip_regs;
static struct spinlock tulip_dma_lock;

static void
tulip_dma_fence(void)
{
  __sync_synchronize();
}

static uint
tulip_dma_addr(const volatile void *p)
{
  // stock xv6 maps kernel RAM at its physical address.
  uint64 a = (uint64)p;
  if (a >> 32)
    panic("tulip: dma address exceeds 32 bits");
  return (uint)a;
}

static uint
tulip_csr_read(uint n)
{
  return tulip_regs[2 * n];
}

static void
tulip_csr_write(uint n, uint v)
{
  tulip_regs[2 * n] = v;
}

static void
tulip_rx_arm(uint i, char *buf)
{
  tulip_rxbuf[i] = buf;
  tulip_rx_ring[i].addr1 = tulip_dma_addr(buf);
  tulip_rx_ring[i].addr2 = 0;
  tulip_rx_ring[i].control = TULIP_DMA_RX_CAP |
                     (i == TULIP_DMA_RING - 1 ? TULIP_DMA_RER : 0);
  tulip_dma_fence();
  tulip_rx_ring[i].status = TULIP_DMA_OWN;
}

/* call once, after the existing PCI/MMIO/reset setup, before enabling DMA */
static void
tulip_dma_init(volatile void *base)
{
  tulip_regs = (volatile uint *)base;
  initlock(&tulip_dma_lock, "tulip");
  tulip_txnext = tulip_rxnext = 0;

  for (uint i = 0; i < TULIP_DMA_RING; i++) {
    tulip_txbuf[i] = 0;
    tulip_tx_ring[i].status = 0;
    tulip_tx_ring[i].control = i == TULIP_DMA_RING - 1 ? TULIP_DMA_TER : 0;
    tulip_tx_ring[i].addr1 = tulip_tx_ring[i].addr2 = 0;

    char *buf = kalloc();
    if (buf == 0)
      panic("tulip: rx allocation");
    tulip_rx_arm(i, buf);
  }

  tulip_dma_fence();
  tulip_csr_write(3, tulip_dma_addr(tulip_rx_ring));
  tulip_csr_write(4, tulip_dma_addr(tulip_tx_ring));
  tulip_csr_write(5, tulip_csr_read(5) & 0x1ffffU);
  // enable tx completion too, so the last packet is eventually freed.
  tulip_csr_write(7, TULIP_DMA_NIS | TULIP_DMA_AIS | TULIP_DMA_TI | TULIP_DMA_RI | TULIP_DMA_RU);
  tulip_csr_write(6, tulip_csr_read(6) |
                  TULIP_DMA_MBO | TULIP_DMA_ST | TULIP_DMA_PR | TULIP_DMA_SR);
  tulip_csr_write(2, 1);
}

/* must hold tulip_dma_lock */
static void
tulip_tx_reap(void)
{
  for (uint i = 0; i < TULIP_DMA_RING; i++) {
    if (tulip_txbuf[i] != 0 && !(tulip_tx_ring[i].status & TULIP_DMA_OWN)) {
      tulip_dma_fence();
      kfree(tulip_txbuf[i]);
      tx_done++;
      tulip_txbuf[i] = 0;
      tulip_tx_ring[i].addr1 = 0;
    }
  }
}

/* returns 0: driver owns buf; -1: caller still owns buf */
static int
tulip_dma_xmit(char *buf, int len)
{
  if (buf == 0 || len < 14 || len > 1514)
    return -1;

  acquire(&tulip_dma_lock);
  tulip_tx_reap();

  uint i = tulip_txnext;
  if ((tulip_tx_ring[i].status & TULIP_DMA_OWN) || tulip_txbuf[i] != 0) {
    tx_full++;
    release(&tulip_dma_lock);
    return -1;
  }

  tulip_txbuf[i] = buf;
  tx_count++;
  tulip_tx_ring[i].addr1 = tulip_dma_addr(buf);
  tulip_tx_ring[i].addr2 = 0;
  tulip_tx_ring[i].control = (uint)len | TULIP_DMA_TX_FS | TULIP_DMA_TX_LS |
                      TULIP_DMA_TX_IC | (i == TULIP_DMA_RING - 1 ? TULIP_DMA_TER : 0);
  tulip_dma_fence();
  tulip_tx_ring[i].status = TULIP_DMA_OWN;
  tulip_dma_fence();
  tulip_txnext = (i + 1) % TULIP_DMA_RING;
  tulip_csr_write(1, 1);
  release(&tulip_dma_lock);
  return 0;
}

/* Serialize the interrupt and the timer fallback, including net_rx order. */
static int tulip_draining;
static void
tulip_dma_intr(void)
{
  acquire(&tulip_dma_lock);
  uint seen = tulip_csr_read(5);
  tulip_csr_write(5, seen & 0x1ffffU);
  tulip_tx_reap();
  if (tulip_draining) {
    release(&tulip_dma_lock);
    return;
  }
  tulip_draining = 1;
  release(&tulip_dma_lock);

  for (;;) {
    acquire(&tulip_dma_lock);
    uint i = tulip_rxnext;
    uint st = tulip_rx_ring[i].status;
    if (st & TULIP_DMA_OWN) {
      tulip_csr_write(2, 1);
      tulip_draining = 0;
      release(&tulip_dma_lock);
      break;
    }

    tulip_dma_fence();
    char *old = tulip_rxbuf[i];
    // 21143 frame length includes the 4-byte FCS.
    uint fl = (st >> 16) & 0x3fffU;
    int good = !(st & TULIP_DMA_RX_ES) &&
               (st & TULIP_DMA_RX_FS) && (st & TULIP_DMA_RX_LS) &&
               fl >= 18 && fl <= TULIP_DMA_RX_CAP;
    char *fresh = good ? kalloc() : 0;
    if (fresh) rx_count++;
    else rx_drop++;

    // If allocation/validation fails, keep the original DMA page.
    tulip_rx_arm(i, fresh ? fresh : old);
    tulip_dma_fence();
    tulip_rxnext = (i + 1) % TULIP_DMA_RING;
    release(&tulip_dma_lock);

    // net_rx may call tulip_xmit (ARP reply); do not hold driver lock.
    if (fresh != 0)
      net_rx(old, fl - 4);
  }
}
