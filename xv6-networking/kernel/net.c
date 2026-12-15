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

// qemu host's ethernet address.
static uint8 host_mac[ETHADDR_LEN] = { 0x52, 0x55, 0x0a, 0x00, 0x02, 0x02 };

static struct spinlock netlock;

// a received UDP datagram waiting in a port's queue.
struct udp_slot {
  char *buf;      // whole ethernet frame; freed by recv/unbind
  uint32 src;     // IP source address, host byte order
  uint16 sport;   // UDP source port, host byte order
  uint16 paylen;  // UDP payload length
  uint16 payoff;  // offset of payload within buf
};

#define QDEPTH 16 // max queued datagrams per port
#define NPORT  32 // number of simultaneously bound ports

// one receive queue per bound UDP port.
struct udp_queue {
  int used;
  uint16 port; // host byte order
  int head;
  int tail;
  int count;
  struct udp_slot slots[QDEPTH];
};

static struct udp_queue queues[NPORT];

// find the queue for a port; caller must hold netlock.
static struct udp_queue *
udp_lookup(uint16 port)
{
  for(int i = 0; i < NPORT; i++){
    if(queues[i].used && queues[i].port == port)
      return &queues[i];
  }
  return 0;
}

void
netinit(void)
{
  initlock(&netlock, "netlock");
  memset(queues, 0, sizeof(queues));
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
  if(port <= 0 || port > 65535)
    return -1;

  acquire(&netlock);
  if(udp_lookup(port)){
    release(&netlock);
    return -1;
  }
  for(int i = 0; i < NPORT; i++){
    if(queues[i].used)
      continue;
    queues[i].used = 1;
    queues[i].port = port;
    queues[i].head = 0;
    queues[i].tail = 0;
    queues[i].count = 0;
    release(&netlock);
    return 0;
  }
  release(&netlock);
  return -1;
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

  acquire(&netlock);
  struct udp_queue *q = udp_lookup(port);
  if(q){
    // drop any unread datagrams and their buffers.
    while(q->count > 0){
      struct udp_slot *s = &q->slots[q->head];
      if(s->buf)
        kfree(s->buf);
      s->buf = 0;
      q->head = (q->head + 1) % QDEPTH;
      q->count--;
    }
    q->used = 0;
    wakeup(q); // wake any recv() waiting on this port
  }
  release(&netlock);

  return 0;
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
  struct proc *p = myproc();
  int dport;
  uint64 srcaddr, sportaddr, bufaddr;
  int maxlen;

  argint(0, &dport);
  argaddr(1, &srcaddr);
  argaddr(2, &sportaddr);
  argaddr(3, &bufaddr);
  argint(4, &maxlen);
  if(maxlen < 0)
    return -1;

  acquire(&netlock);
  struct udp_queue *q = udp_lookup(dport);
  if(q == 0){
    release(&netlock);
    return -1; // bind(dport) was not called
  }

  while(q->count == 0){
    // register the channel first, then release the lock so that
    // an arriving packet can wake us without a lost-wakeup race.
    sleep_prepare(q);
    release(&netlock);
    sleep();
    acquire(&netlock);
    q = udp_lookup(dport);
    if(q == 0){
      release(&netlock);
      return -1; // unbound while we were waiting
    }
  }

  struct udp_slot *s = &q->slots[q->head];
  char *buf = s->buf;
  uint32 src = s->src;
  uint16 sport = s->sport;
  int paylen = s->paylen;
  int payoff = s->payoff;
  s->buf = 0;
  q->head = (q->head + 1) % QDEPTH;
  q->count--;

  release(&netlock);

  int n = paylen;
  if(n > maxlen)
    n = maxlen;

  if(copyout(p->pagetable, p->sz, srcaddr, (char *)&src, sizeof(src)) < 0 ||
     copyout(p->pagetable, p->sz, sportaddr, (char *)&sport, sizeof(sport)) < 0 ||
     (n > 0 && copyout(p->pagetable, p->sz, bufaddr, buf + payoff, n) < 0)){
    kfree(buf);
    return -1;
  }

  kfree(buf);
  return n;
}

// This code is lifted from FreeBSD's ping.c, and is copyright by the Regents
// of the University of California.
static unsigned short
in_cksum(const unsigned char *addr, int len)
{
  int nleft = len;
  const unsigned short *w = (const unsigned short *)addr;
  unsigned int sum = 0;
  unsigned short answer = 0;

  /*
   * Our algorithm is simple, using a 32 bit accumulator (sum), we add
   * sequential 16 bit words to it, and at the end, fold back all the
   * carry bits from the top 16 bits into the lower 16 bits.
   */
  while (nleft > 1)  {
    sum += *w++;
    nleft -= 2;
  }

  /* mop up an odd byte, if necessary */
  if (nleft == 1) {
    *(unsigned char *)(&answer) = *(const unsigned char *)w;
    sum += answer;
  }

  /* add back carry outs from top 16 bits to low 16 bits */
  sum = (sum & 0xffff) + (sum >> 16);
  sum += (sum >> 16);
  /* guaranteed now that the lower 16 bits of sum are correct */

  answer = ~sum; /* truncate to 16 bits */
  return answer;
}

//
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

  // the tulip TX descriptor length field is 11 bits, so a frame must
  // fit in 2047 bytes; reject longer requests instead of truncating.
  if(len < 0 ||
     len > 2047 - (int)(sizeof(struct eth) + sizeof(struct ip) + sizeof(struct udp)))
    return -1;
  int total = len + sizeof(struct eth) + sizeof(struct ip) + sizeof(struct udp);

  char *buf = kalloc();
  if(buf == 0){
    printk("sys_send: kalloc failed\n");
    return -1;
  }
  memset(buf, 0, PGSIZE);

  struct eth *eth = (struct eth *) buf;
  memmove(eth->dhost, host_mac, ETHADDR_LEN);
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
  ip->ip_sum = in_cksum((unsigned char *)ip, sizeof(*ip));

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

  tulip_xmit(buf, total);

  return 0;
}

void
ip_rx(char *buf, int len)
{
  // don't delete this printk; make grade depends on it.
  static int seen_ip = 0;
  if(seen_ip == 0)
    printk("ip_rx: received an IP packet\n");
  seen_ip = 1;

  printk("."); // help Tulip receive debugging; delete if you want to.

  struct eth *eth = (struct eth *)buf;
  struct ip *ip = (struct ip *)(eth + 1);
  int avail = len - sizeof(struct eth);

  if(avail < sizeof(struct ip))
    goto drop;
  int ihl = (ip->ip_vhl & 0xf) * 4;
  if((ip->ip_vhl >> 4) != 4 || ihl < sizeof(struct ip) || ihl > avail)
    goto drop;
  if(ip->ip_p != IPPROTO_UDP)
    goto drop;
  int iplen = ntohs(ip->ip_len);
  if(iplen < ihl + (int)sizeof(struct udp) || iplen > avail)
    goto drop;

  struct udp *udp = (struct udp *)((char *)ip + ihl);
  int ulen = ntohs(udp->ulen);
  if(ulen < sizeof(struct udp) || ulen > iplen - ihl)
    goto drop;

  uint16 dport = ntohs(udp->dport);
  uint16 sport = ntohs(udp->sport);
  uint32 src = ntohl(ip->ip_src);
  int paylen = ulen - sizeof(struct udp);
  int payoff = (int)((char *)(udp + 1) - buf);

  acquire(&netlock);
  struct udp_queue *q = udp_lookup(dport);
  if(q == 0 || q->count >= QDEPTH){
    // unbound port or full queue: drop the new datagram.
    release(&netlock);
    goto drop;
  }

  struct udp_slot *s = &q->slots[q->tail];
  s->buf = buf; // ownership moves to the queue
  s->src = src;
  s->sport = sport;
  s->paylen = paylen;
  s->payoff = payoff;
  q->tail = (q->tail + 1) % QDEPTH;
  q->count++;
  wakeup(q);
  release(&netlock);
  return;

drop:
  kfree(buf);
}

//
// send an ARP reply packet to tell qemu to map
// xv6's ip address to its ethernet address.
// this is the bare minimum needed to persuade
// qemu to send IP packets to xv6; the real ARP
// protocol is more complex.
//
void
arp_rx(char *inbuf)
{
  static int seen_arp = 0;

  if(seen_arp){
    kfree(inbuf);
    return;
  }
  printk("arp_rx: received an ARP packet\n");
  seen_arp = 1;

  struct eth *ineth = (struct eth *) inbuf;
  struct arp *inarp = (struct arp *) (ineth + 1);

  char *buf = kalloc();
  if(buf == 0)
    panic("send_arp_reply");
  
  struct eth *eth = (struct eth *) buf;
  memmove(eth->dhost, ineth->shost, ETHADDR_LEN); // ethernet destination = query source
  memmove(eth->shost, local_mac, ETHADDR_LEN); // ethernet source = xv6's ethernet address
  eth->type = htons(ETHTYPE_ARP);

  struct arp *arp = (struct arp *)(eth + 1);
  arp->hrd = htons(ARP_HRD_ETHER);
  arp->pro = htons(ETHTYPE_IP);
  arp->hln = ETHADDR_LEN;
  arp->pln = sizeof(uint32);
  arp->op = htons(ARP_OP_REPLY);

  memmove(arp->sha, local_mac, ETHADDR_LEN);
  arp->sip = htonl(local_ip);
  memmove(arp->tha, ineth->shost, ETHADDR_LEN);
  arp->tip = inarp->sip;

  tulip_xmit(buf, sizeof(*eth) + sizeof(*arp));

  kfree(inbuf);
}

//
// the tulip driver should call net_rx() for each
// packet received. net_rx() always calls kfree(buf).
//
void
net_rx(char *buf, int len)
{
  struct eth *eth = (struct eth *) buf;

  if(len >= sizeof(struct eth) + sizeof(struct arp) &&
     ntohs(eth->type) == ETHTYPE_ARP){
    arp_rx(buf);
  } else if(len >= sizeof(struct eth) + sizeof(struct ip) &&
     ntohs(eth->type) == ETHTYPE_IP){
    ip_rx(buf, len);
  } else {
    printk("net_rx: unknown ether type %x\n", ntohs(eth->type));
    kfree(buf);
  }
}
