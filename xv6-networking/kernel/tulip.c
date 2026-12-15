//
// A driver for qemu's "tulip" DEC 21143 NIC.
//
// see: Digital Semiconductor 21143 PCI/CardBus 10/100-Mb Ethernet
//      LAN Controller Hardware Reference Manual
//

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

// the two descriptor rings are small; 16 entries is enough for the lab.
#define TX_RING_SIZE 16
// receive bursts (e.g. ping3's 257 packets plus the bracketing packets)
// can arrive faster than the CPU drains them; a ring this large lets the
// NIC absorb the whole burst instead of dropping the last packet.
#define RX_RING_SIZE 512

// large enough for a maximum-size ethernet frame (1518 bytes + FCS),
// so every frame fits in one descriptor.
#define RX_BUFSIZE 2047

// CSR numbers (CSR n is at byte offset n*8).
#define CSR1 1 // transmit poll demand
#define CSR2 2 // receive poll demand
#define CSR3 3 // receive descriptor base
#define CSR4 4 // transmit descriptor base
#define CSR5 5 // status (write 1 to clear)
#define CSR6 6 // command / operation mode
#define CSR7 7 // interrupt enable mask

// CSR5 status bits.
#define CSR5_TI (1u << 0)  // transmit interrupt
#define CSR5_RI (1u << 6)  // receive interrupt

// CSR6 command bits.
#define CSR6_SR  (1u << 1)  // start receive
#define CSR6_PR  (1u << 6)  // promiscuous mode
#define CSR6_ST  (1u << 13) // start transmit
#define CSR6_MBO (1u << 25) // must be one

// CSR7 interrupt enable bits.
#define CSR7_TIM (1u << 0)  // transmit interrupt enable
#define CSR7_RIM (1u << 6)  // receive interrupt enable
#define CSR7_NIM (1u << 16) // normal interrupt summary enable

// descriptor bits.
#define DESC_OWN  (1u << 31) // TDES0/RDES0: NIC owns the descriptor
#define TDES1_FS  (1u << 29) // first segment of frame
#define TDES1_LS  (1u << 30) // last segment of frame
#define TDES1_IC  (1u << 31) // interrupt on completion
#define TDES1_TER (1u << 25) // end of tx ring
#define RDES0_FS  (1u << 9)  // first segment of frame
#define RDES0_LS  (1u << 8)  // last segment of frame
#define RDES0_FL_SHIFT 16    // frame length field
#define RDES0_FL_MASK  0x3fff
#define RDES1_RER (1u << 25) // end of rx ring

// a 21143 descriptor; the same layout is used for tx and rx.
struct desc {
  uint32 status;  // TDES0 / RDES0
  uint32 control; // TDES1 / RDES1
  uint32 addr;    // buffer address
  uint32 addr2;   // unused
};

static struct desc tx_ring[TX_RING_SIZE] __attribute__((aligned(16)));
static struct desc rx_ring[RX_RING_SIZE] __attribute__((aligned(16)));

// the CSRs are 32 bits wide but sit 8 bytes apart.
static volatile uint32 *regs;

static struct spinlock txlock;
static struct spinlock rxlock;
static int tx_next;

// free transmit buffers whose descriptors the NIC has released.
static void
tx_reclaim(void)
{
  for(int i = 0; i < TX_RING_SIZE; i++){
    if((tx_ring[i].status & DESC_OWN) == 0 && tx_ring[i].addr != 0){
      kfree((void *)(uint64)tx_ring[i].addr);
      tx_ring[i].addr = 0;
    }
  }
}

// give a fresh buffer to RX descriptor i and hand it back to the NIC.
static void
rx_refill(struct desc *d, int i)
{
  char *buf = kalloc();
  if(buf == 0)
    panic("tulip: kalloc rx buffer");
  d->status = 0;
  d->control = RX_BUFSIZE | (i == RX_RING_SIZE - 1 ? RDES1_RER : 0);
  d->addr = (uint32)(uint64)buf;
  d->addr2 = 0;
  __sync_synchronize();
  d->status = DESC_OWN;
}

// called from devintr() for TULIP_IRQ.
void
tulip_intr(void)
{
  uint32 status = regs[CSR5 * 2];
  if(status == 0)
    return;
  regs[CSR5 * 2] = status; // write 1 to clear

  acquire(&txlock);
  tx_reclaim();
  release(&txlock);

  // one interrupt may cover several received packets.  refill each
  // descriptor before processing its packet, so the NIC never runs
  // dry while the network stack is busy with an earlier packet.
  if(status & CSR5_RI){
    acquire(&rxlock);
    for(int i = 0; i < RX_RING_SIZE; i++){
      struct desc *d = &rx_ring[i];
      uint32 st = d->status;
      if(st & DESC_OWN)
        continue;

      char *buf = (char *)(uint64)d->addr;
      int len = (st >> RDES0_FL_SHIFT) & RDES0_FL_MASK;
      if(len > RX_BUFSIZE)
        len = RX_BUFSIZE;

      rx_refill(d, i); // hand a fresh buffer back immediately

      // only hand complete single-buffer frames to the network stack.
      if((st & (RDES0_FS | RDES0_LS)) == (RDES0_FS | RDES0_LS))
        net_rx(buf, len); // net_rx() frees buf
      else
        kfree(buf); // drop a partial frame
    }
    release(&rxlock);
  }

  // tell the NIC the RX descriptors are ready again.
  regs[CSR2 * 2] = 1;
}

//
// called by pci_init().
// csrs is the memory address at which the
// tulip's 16 command and status registers (CSRs) are mapped.
//
void
tulip_init(volatile uint64 *csrs)
{
  regs = (volatile uint32 *)csrs;
  initlock(&txlock, "tulip_tx");
  initlock(&rxlock, "tulip_rx");
  tx_next = 0;

  memset(tx_ring, 0, sizeof(tx_ring));
  memset(rx_ring, 0, sizeof(rx_ring));

  for(int i = 0; i < RX_RING_SIZE; i++)
    rx_refill(&rx_ring[i], i);

  regs[CSR3 * 2] = (uint32)(uint64)rx_ring;
  regs[CSR4 * 2] = (uint32)(uint64)tx_ring;
  // no transmit-completion interrupt: one interrupt per packet starves
  // receive processing during bursts; completed TX buffers are reclaimed
  // in tulip_xmit() and on each receive interrupt.
  regs[CSR7 * 2] = CSR7_RIM | CSR7_NIM;
  regs[CSR6 * 2] = CSR6_MBO | CSR6_ST | CSR6_PR | CSR6_SR;

  __sync_synchronize();
}

//
// buf contains an ethernet frame.
// tulip_xmit() should ask the tulip NIC to transmit the packet.
// the tulip driver should kfree(buf) when it's done.
//
void
tulip_xmit(char *buf, int len)
{
  push_off();
  acquire(&txlock);

  tx_reclaim();

  // find a free descriptor (the NIC has cleared its OWN bit).
  int i = -1;
  for(int n = 0; n < TX_RING_SIZE; n++){
    int j = (tx_next + n) % TX_RING_SIZE;
    if((tx_ring[j].status & DESC_OWN) == 0){
      i = j;
      break;
    }
  }
  if(i < 0){
    printk("tulip_xmit: tx ring full, dropping packet\n");
    kfree(buf);
    release(&txlock);
    pop_off();
    return;
  }

  if(len > 0x7ff)
    len = 0x7ff;

  tx_ring[i].status = 0;
  tx_ring[i].control = TDES1_FS | TDES1_LS | (len & 0x7ff) |
                      (i == TX_RING_SIZE - 1 ? TDES1_TER : 0);
  tx_ring[i].addr = (uint32)(uint64)buf;
  tx_ring[i].addr2 = 0;
  __sync_synchronize();
  tx_ring[i].status = DESC_OWN;
  tx_next = (i + 1) % TX_RING_SIZE;

  regs[CSR1 * 2] = 1; // ask the NIC to transmit

  // pick up descriptors the NIC has already finished (qemu processes
  // the transmit list synchronously); on real hardware any stragglers
  // are reclaimed by the next xmit or interrupt.
  __sync_synchronize();
  tx_reclaim();

  release(&txlock);
  pop_off();
}
