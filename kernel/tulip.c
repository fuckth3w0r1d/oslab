//
// A driver for qemu's "tulip" DEC 21143 NIC.
//
// see: Digital Semiconductor 21143 PCI/CardBus 10/100-Mb/s Ethernet
//      LAN Controller Hardware Reference Manual
//

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "tulip_driver.inc"

//
// called by pci_init().
// csrs is the memory address at which the
// tulip's 16 command and status registers (CSRs) are mapped.
//
void
tulip_init(volatile uint64 *csrs)
{
  tulip_dma_init(csrs);
}


//
// buf contains an ethernet frame.
// tulip_xmit() should ask the tulip NIC to transmit the packet.
// the tulip driver should kfree(buf) when it's done.
//
int
tulip_xmit(char *buf, int len)
{
  int rc = tulip_dma_xmit(buf, len);
  if (rc < 0)
    kfree(buf);
  return rc;
}

void
tulip_stats(void)
{
  acquire(&tulip_dma_lock);
  printk("tulip tx=%d done=%d full=%d rx=%d drop=%d rxpages=%d\n",
         tx_count, tx_done, tx_full, rx_count, rx_drop, TULIP_DMA_RING);
  release(&tulip_dma_lock);
}

void
tulip_intr(void)
{
  tulip_dma_intr();
}
