// Ethernet, ARP, IP and DHCP, and the task that looks after them.
#include "os.h"
#include "net.h"

struct net_info net;
static struct task *task;
static bool present;
#define LOCAL 0x7f000001

void net_wake(void) { if (task) task_wake(task); }
u16 checksum(const u8 *b, int n, u32 sum) {
    for (; n > 1; n -= 2, b += 2) sum += get16(b);
    if (n) sum += *b << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}
u16 transport_checksum(int proto, u32 from, u32 to, const u8 *b, int n) {
    return checksum(b, n, (from >> 16) + (from & 0xffff) + (to >> 16) + (to & 0xffff) + proto + n);
}

// ---- Ethernet and ARP ------------------------------------------------------------------
static const u8 everyone[6] = {255, 255, 255, 255, 255, 255};
static struct neighbour { u32 ip, asked, seen; u8 mac[6]; bool known; u8 *waiting; int len; } neighbours[16]; // waiting: a packet for it
static void ethernet(const u8 *to, int type, u8 *frame, int n) { // frame has 14 bytes of room in front
    memcpy(frame, to, 6);
    memcpy(frame + 6, net_mac, 6);
    put16(frame + 12, type);
    net.sent++;
    net.sent_bytes += n;
    card_send(frame, n + 14);
}
static void arp(int op, const u8 *mac, u32 ip) {
    u8 f[42];
    put32(f + 14, 0x00010800);
    put32(f + 18, 0x06040000 | op);
    memcpy(f + 22, net_mac, 6);
    put32(f + 28, net.ip);
    memcpy(f + 32, op == 1 ? (const u8 *)"\0\0\0\0\0" : mac, 6);
    put32(f + 38, ip);
    ethernet(mac, 0x806, f, 28);
}
static struct neighbour *neighbour(u32 ip, bool add) {
    struct neighbour *old = neighbours;
    for (int i = 0; i < LEN(neighbours); i++) {
        if (neighbours[i].ip == ip) return &neighbours[i];
        if ((int)(neighbours[i].seen - old->seen) < 0) old = &neighbours[i];
    }
    if (!add) return NULL;
    kfree(old->waiting);
    *old = (struct neighbour){.ip = ip, .seen = ticks_ms};
    return old;
}
static void arp_input(const u8 *b, int n) {
    if (n < 28 || get32(b) != 0x00010800) return;
    u32 from = get32(b + 14), to = get32(b + 24);
    bool ours = net.ip && to == net.ip;
    struct neighbour *k = neighbour(from, ours);
    if (k) {
        memcpy(k->mac, b + 8, 6);
        k->known = true;
        k->seen = ticks_ms;
        if (k->waiting) {
            ethernet(k->mac, 0x800, k->waiting, k->len);
            kfree(k->waiting);
            k->waiting = NULL;
        }
    }
    if (ours && get16(b + 6) == 1) arp(2, b + 8, from);
}

// ---- IP ------------------------------------------------------------------------------------
static struct loop { struct loop *next; int n; u8 b[]; } *loops, **last_loop = &loops; // packets to ourselves
u32 ip_source(u32 to) { return to >> 24 == 127 ? to : net.ip; }
static void ip_header(u8 *h, int proto, u32 from, u32 to, int n) {
    static u16 id;
    put32(h, 0x45000000 | (n + 20));
    put16(h + 4, ++id);
    put16(h + 6, 0x4000); // in one piece
    h[8] = 64;
    h[9] = proto;
    put16(h + 10, 0);
    put32(h + 12, from);
    put32(h + 16, to);
    put16(h + 10, checksum(h, 20, 0));
}
bool ip_send(int proto, u32 to, const u8 *body, int n) {
    u32 from = ip_source(to);
    if (to >> 24 == 127 || (net.ip && to == net.ip)) {
        struct loop *l = kmalloc_try(sizeof *l + n + 20);
        if (!l) return true; // lost, as packets may be
        l->next = NULL;
        l->n = n + 20;
        ip_header(l->b, proto, from, to, n);
        memcpy(l->b + 20, body, n);
        *last_loop = l;
        last_loop = &l->next;
        net_wake();
        return true;
    }
    if (!present || (!net.up && to != 0xffffffff)) return false;
    u8 f[14 + 1500];
    if (n + 20 > 1500) return false;
    ip_header(f + 14, proto, from, to, n);
    memcpy(f + 34, body, n);
    if (to == 0xffffffff) { ethernet(everyone, 0x800, f, n + 20); return true; }
    u32 hop = (to ^ net.ip) & net.mask ? net.gateway : to;
    if (!hop) return false;
    struct neighbour *k = neighbour(hop, true);
    if (k->known) { ethernet(k->mac, 0x800, f, n + 20); return true; }
    kfree(k->waiting);
    if ((k->waiting = kmalloc_try(n + 34))) memcpy(k->waiting, f, k->len = n + 34), k->len = n + 20;
    if (!k->asked || ticks_ms - k->asked > 500) k->asked = ticks_ms, arp(1, everyone, hop);
    return true;
}
static void dhcp_input(const u8 *b, int n);
static void ip_input(u8 *b, int n) {
    int head = (b[0] & 15) * 4, len = get16(b + 2);
    if (n < 20 || b[0] >> 4 != 4 || head < 20 || len < head || len > n || checksum(b, head, 0)) return;
    if (get16(b + 6) & 0x3fff) return; // a fragment; nobody we talk to makes any
    u32 from = get32(b + 12), to = get32(b + 16);
    net.received++;
    net.received_bytes += len;
    u8 *body = b + head;
    n = len - head;
    if (b[9] == IP_UDP && n > 8 && get16(body + 2) == 68) { dhcp_input(body + 8, n - 8); return; }
    if (to != net.ip && to >> 24 != 127) return;
    if (b[9] == IP_ICMP && n >= 8 && body[0] == 8 && !checksum(body, n, 0)) { // a ping: send it back
        body[0] = 0;
        put16(body + 2, 0);
        put16(body + 2, checksum(body, n, 0));
        ip_send(IP_ICMP, from, body, n);
        return;
    }
    sock_input(b[9], from, to, body, n);
}

// ---- DHCP: an address, please ------------------------------------------------------------------
static struct { u32 id, server, offer, next, wait, lease; int step; } dhcp; // step: 0 discover, 1 request, 2 have one
static void dhcp_send(void) {
    u8 b[8 + 240 + 32], *o = b + 8 + 240;
    memset(b, 0, sizeof b);
    put16(b, 68);
    put16(b + 2, 67);
    put32(b + 8, 0x01010600);
    put32(b + 12, dhcp.id);
    put16(b + 18, 0x8000); // answer to everyone, as we have no address
    memcpy(b + 36, net_mac, 6);
    put32(b + 8 + 236, 0x63825363);
    *o++ = 53, *o++ = 1, *o++ = dhcp.step ? 3 : 1;
    if (dhcp.step) {
        *o++ = 50, *o++ = 4, put32(o, dhcp.offer), o += 4;
        *o++ = 54, *o++ = 4, put32(o, dhcp.server), o += 4;
    }
    *o++ = 55, *o++ = 3, *o++ = 1, *o++ = 3, *o++ = 6; // mask, gateway, name server
    *o++ = 255;
    put16(b + 4, sizeof b);
    put16(b + 6, 0);
    u32 keep = net.ip;
    net.ip = 0; // comes from nobody
    put16(b + 6, transport_checksum(IP_UDP, 0, 0xffffffff, b, sizeof b));
    ip_send(IP_UDP, 0xffffffff, b, sizeof b);
    net.ip = keep;
}
static void dhcp_input(const u8 *b, int n) {
    if (n < 240 || b[0] != 2 || get32(b + 4) != dhcp.id || get32(b + 236) != 0x63825363) return;
    int kind = 0;
    u32 mask = 0xffffff00, gateway = 0, dns = 0, lease = 86400, server = 0;
    for (int i = 240; i + 1 < n && b[i] != 255;) {
        if (!b[i]) { i++; continue; }
        const u8 *v = b + i + 2;
        int len = b[i + 1];
        if (i + 2 + len > n) return;
        if (b[i] == 53 && len) kind = *v;
        if (len >= 4) {
            u32 x = get32(v);
            if (b[i] == 1) mask = x;
            if (b[i] == 3) gateway = x;
            if (b[i] == 6) dns = x;
            if (b[i] == 51) lease = x;
            if (b[i] == 54) server = x;
        }
        i += 2 + len;
    }
    if (kind == 2 && !dhcp.step) {
        dhcp.offer = get32(b + 16);
        dhcp.server = server;
        dhcp.step = 1;
        dhcp.next = ticks_ms;
    } else if (kind == 5 && dhcp.step == 1) {
        bool first = !net.up;
        net.ip = get32(b + 16);
        net.mask = mask;
        net.gateway = gateway;
        net.dns = dns ? dns : gateway;
        net.up = true;
        dhcp.step = 2;
        dhcp.next = ticks_ms + CLAMP(lease / 2, 60u, 1000000u) * 1000;
        if (first) klog("net: address %u.%u.%u.%u", net.ip >> 24, net.ip >> 16 & 255, net.ip >> 8 & 255, net.ip & 255);
    } else if (kind == 6) dhcp.step = 0, net.up = false, net.ip = 0, dhcp.next = ticks_ms + 2000;
}
static void dhcp_timer(void) {
    if (!present || (int)(ticks_ms - dhcp.next) < 0) return;
    if (dhcp.step == 2) dhcp.step = 1, dhcp.wait = 0; // half the lease is over: ask to keep it
    if (dhcp.wait > 16000) dhcp.step = 0;
    if (!dhcp.id) dhcp.id = (rnd() ^ get32(net_mac + 2)) | 1;
    dhcp.wait = CLAMP(dhcp.wait * 2, 1000u, 32000u);
    dhcp.next = ticks_ms + dhcp.wait;
    dhcp_send();
}

// ---- the task ---------------------------------------------------------------------------------------
static void net_task(void *arg) {
    (void)arg;
    u8 *frame = kmalloc(1600);
    for (;;) {
        for (int n; (n = card_receive(frame + 2, 1598));) { // + 2: IP headers end up aligned
            int type = get16(frame + 14);
            if (type == 0x806) arp_input(frame + 16, n - 14);
            else if (type == 0x800) ip_input(frame + 16, n - 14);
        }
        while (loops) {
            struct loop *l = loops;
            if (!(loops = l->next)) last_loop = &loops;
            ip_input(l->b, l->n);
            kfree(l);
        }
        dhcp_timer();
        sock_timers();
        u32 wait = sock_busy() ? 20 : net.up || !present ? 1000 : 200;
        __asm__ volatile("cli");
        if (!loops && !card_pending()) {
            current->wake = ticks_ms + wait;
            current->state = T_SLEEP;
        }
        __asm__ volatile("sti");
        yield();
    }
}
void net_init(void) {
    present = card_init();
    if (present) klog("net: ne2000, %02x:%02x:%02x:%02x:%02x:%02x", net_mac[0], net_mac[1], net_mac[2], net_mac[3], net_mac[4], net_mac[5]);
    task = task_spawn("net", net_task, NULL);
}
