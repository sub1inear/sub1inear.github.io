// Driver for NE2000 network cards, the PCI kind that v86 and QEMU offer.
#include "os.h"
#include "net.h"

#define TX_PAGE 0x40 // the card's memory, in pages of 256 bytes: one packet to send,
#define RX_START 0x46 // then a ring of received ones
#define RX_STOP 0x80
enum { CR, PSTART, PSTOP, BNRY, TPSR, TBCR0, TBCR1, ISR, RSAR0, RSAR1, RBCR0, RBCR1, RCR, TCR, DCR, IMR, DATA, RESET = 0x1f };
#define IRQS 0x1b // received, sent badly, ring full
static u16 io;
static int irq = -1;
static volatile bool pending;
u8 net_mac[6];

static u32 pci_read(int dev, int reg) { outl(0xcf8, 0x80000000u | dev << 11 | reg); return inl(0xcfc); }
static void pci_write(int dev, int reg, u32 v) { outl(0xcf8, 0x80000000u | dev << 11 | reg); outl(0xcfc, v); }
static void remote(int at, int n, bool write) { // announces a transfer to or from the card's memory
    outb(io + RBCR0, n);
    outb(io + RBCR1, n >> 8);
    outb(io + RSAR0, at);
    outb(io + RSAR1, at >> 8);
    outb(io + CR, write ? 0x12 : 0x0a);
}
static void copy_in(int at, u8 *b, int n) {
    remote(at, (n + 1) & ~1, false);
    for (int i = 0; i < n; i += 2) {
        u16 v = inw(io + DATA);
        b[i] = v;
        if (i + 1 < n) b[i + 1] = v >> 8;
    }
    outb(io + ISR, 0x40);
}
bool card_init(void) {
    int dev = 0;
    while (dev < 32 && pci_read(dev, 0) != 0x802910ec) dev++;
    if (dev == 32) return false;
    pci_write(dev, 4, pci_read(dev, 4) | 1); // answer on its ports
    io = pci_read(dev, 0x10) & ~3;
    irq = pci_read(dev, 0x3c) & 255;
    outb(io + RESET, inb(io + RESET));
    for (int i = 0; i < 10000 && !(inb(io + ISR) & 0x80); i++) {}
    outb(io + CR, 0x21); // stop
    outb(io + DCR, 0x49);
    outb(io + RBCR0, 0);
    outb(io + RBCR1, 0);
    outb(io + RCR, 0x20);
    outb(io + TCR, 2);
    outb(io + CR, 0x22);
    u8 prom[12]; // every byte is there twice
    copy_in(0, prom, 12);
    for (int i = 0; i < 6; i++) net_mac[i] = prom[i * 2];
    outb(io + CR, 0x21);
    outb(io + TPSR, TX_PAGE);
    outb(io + PSTART, RX_START);
    outb(io + BNRY, RX_START);
    outb(io + PSTOP, RX_STOP);
    outb(io + CR, 0x61); // the second page of registers: our address, and where to receive to
    for (int i = 0; i < 6; i++) outb(io + 1 + i, net_mac[i]);
    outb(io + 7, RX_START + 1);
    for (int i = 0; i < 8; i++) outb(io + 8 + i, 0xff);
    outb(io + CR, 0x22); // go
    outb(io + TCR, 0);
    outb(io + RCR, 0x04); // packets for us, and for everyone
    outb(io + ISR, 0xff);
    if (irq > 2 && irq < 16) irq_enable(irq);
    else irq = -1; // looked after by the timer then
    outb(io + IMR, IRQS);
    return true;
}
void card_irq(int n) {
    if (n != irq || !io) return;
    if (inb(io + CR) & 0xc0) return; // cannot happen, as interrupts are off then
    if (!(inb(io + ISR) & IRQS)) return;
    outb(io + IMR, 0); // quiet, until the network task has emptied the ring
    pending = true;
    net_wake();
}
bool card_pending(void) { return pending; }
void card_send(const u8 *b, int n) {
    int size = MAX(n, 60);
    for (int i = 0; i < 100000 && (inb(io + CR) & 4); i++) {} // the one before
    remote(TX_PAGE << 8, (size + 1) & ~1, true);
    for (int i = 0; i < size; i += 2) outw(io + DATA, (i < n ? b[i] : 0) | (i + 1 < n ? b[i + 1] << 8 : 0));
    for (int i = 0; i < 10000 && !(inb(io + ISR) & 0x40); i++) {}
    outb(io + ISR, 0x40);
    outb(io + TPSR, TX_PAGE);
    outb(io + TBCR0, size);
    outb(io + TBCR1, size >> 8);
    outb(io + CR, 0x26);
}
int card_receive(u8 *b, int cap) { // one packet, or 0
    static int next = RX_START + 1;
    if (!io) return 0;
    for (;;) {
        outb(io + ISR, IRQS); // before looking, so that one arriving now interrupts again
        __asm__ volatile("cli");
        outb(io + CR, 0x62);
        int end = inb(io + 7);
        outb(io + CR, 0x22);
        __asm__ volatile("sti");
        if (next == end) break;
        u8 head[4]; // status, next page, length
        copy_in(next << 8, head, 4);
        int n = (head[2] | head[3] << 8) - 4, at = (next << 8) + 4, first = MIN(n, (RX_STOP << 8) - at);
        if (head[1] < RX_START || head[1] >= RX_STOP || n < 14 || n > 1518) { // lost our place: start over
            next = end;
        } else {
            next = head[1];
            if (n > cap) n = 0;
            else {
                copy_in(at, b, first);
                if (n > first) copy_in(RX_START << 8, b + first, n - first);
            }
        }
        outb(io + BNRY, next == RX_START ? RX_STOP - 1 : next - 1);
        if (n >= 14 && n <= cap) return n;
    }
    pending = false;
    outb(io + IMR, IRQS);
    return 0;
}
