// Sockets: TCP, UDP, and ICMP for ping. Programs hold them as files.
#include "os.h"
#include "net.h"

#define RX_SIZE (48 << 10)
#define TX_SIZE (32 << 10)
#define MSS 1460
enum { CLOSED, LISTEN, SYN_SENT, SYN_RECEIVED, OPEN };
enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };
struct datagram { struct datagram *next; struct sys_addr from; int n; u8 b[]; };
struct sock {
    struct sock *next;
    int type, state, err;  // err: reported once
    struct sys_addr far;   // the other side
    u16 port;
    bool closed;           // no program holds it any more
    u32 timeout, deadline; // for a program that waits; 0: no limit
    bool late;             // the deadline has passed
    struct datagram *queue;
    int queued;
    // TCP. Sequence numbers wrap around, so they are only compared by difference.
    struct sock *parent;   // the listening socket, until the connection is accepted
    u8 *rx, *tx;           // rings
    u32 rx_at, rx_len, tx_at, tx_len; // tx: from una on, sent or not
    u32 una, nxt, top, window, rcv_nxt; // una: first byte not confirmed; nxt: next to send; top: highest ever sent
    u32 room, threshold;   // how much may be under way, by our own judgement
    u32 rto, srtt, rttvar, timer, timed_seq, timed_at; // timer: when to send again, 0: off
    int tries, repeats;
    bool fin_wanted, fin_in, fin_confirmed, ack_now, timing;
    u32 mss;               // the largest piece the other side takes
    bool lingering;        // only waiting for stray packets now
    u32 over;              // when to forget a closed connection
};
static struct sock *socks;

static void tcp_output(struct sock *s);
static struct sock *sock_new(int type) {
    struct sock *s = kmalloc(sizeof *s);
    s->type = type;
    s->next = socks;
    socks = s;
    return s;
}
static void sock_free(struct sock *s) {
    struct sock **p = &socks;
    while (*p != s) p = &(*p)->next;
    *p = s->next;
    for (struct datagram *d; (d = s->queue); kfree(d)) s->queue = d->next;
    kfree(s->rx);
    kfree(s->tx);
    kfree(s);
}
static bool port_used(int type, u16 port) {
    for (struct sock *s = socks; s; s = s->next) if (s->type == type && s->port == port && !s->parent && (!s->closed || s->state == LISTEN)) return true;
    return false;
}
static u16 free_port(int type) {
    static u16 last;
    if (!last) last = rnd();
    do last = 49152 + (last + 1) % 16384; while (port_used(type, last));
    return last;
}
static bool wait_sock(struct sock *s) { // false: a signal, or too late
    if (s->late) return false;
    if (s->timeout && !s->deadline) s->deadline = (ticks_ms + s->timeout) | 1;
    return wait_on(s) && !s->late;
}
static int waited(struct sock *s, int r) { // tidies up behind a wait, and makes a result of it
    bool late = s->late;
    s->deadline = 0;
    s->late = false;
    return r == -E_RESTART && late ? -E_TIMEDOUT : r;
}

// ---- TCP: sending ---------------------------------------------------------------------------
static void segment(struct sock *s, u32 seq, int flags, u32 from, int n) { // from: where in tx its data starts
    u8 b[24 + MSS];
    int head = flags & SYN ? 24 : 20;
    put16(b, s->port);
    put16(b + 2, s->far.port);
    put32(b + 4, seq);
    put32(b + 8, flags & ACK ? s->rcv_nxt : 0);
    b[12] = head << 2;
    b[13] = flags;
    put16(b + 14, RX_SIZE - s->rx_len);
    put32(b + 16, 0);
    if (flags & SYN) put32(b + 20, 0x02040000 | MSS);
    for (int i = 0; i < n; i++) b[head + i] = s->tx[(s->tx_at + from + i) % TX_SIZE];
    put16(b + 16, transport_checksum(IP_TCP, ip_source(s->far.ip), s->far.ip, b, head + n));
    s->ack_now = false;
    ip_send(IP_TCP, s->far.ip, b, head + n);
}
static void reset(u32 to, const u8 *b, int n) { // "there is nobody here"
    u8 r[20];
    int flags = b[13];
    if (flags & RST) return;
    memset(r, 0, sizeof r);
    memcpy(r, b + 2, 2);
    memcpy(r + 2, b, 2);
    if (flags & ACK) memcpy(r + 4, b + 8, 4), r[13] = RST;
    else put32(r + 8, get32(b + 4) + n - (b[12] >> 4) * 4 + !!(flags & SYN) + !!(flags & FIN)), r[13] = RST | ACK;
    r[12] = 5 << 4;
    put16(r + 16, transport_checksum(IP_TCP, ip_source(to), to, r, 20));
    ip_send(IP_TCP, to, r, 20);
}
static void arm(struct sock *s) { s->timer = (ticks_ms + s->rto) | 1; }
static void tcp_output(struct sock *s) {
    if (s->state != OPEN) return;
    for (;;) {
        u32 under_way = s->nxt - s->una, limit = MIN(s->window, s->room);
        if (under_way > s->tx_len) break; // the end is sent too
        u32 left = s->tx_len - under_way, n = MIN(MIN(left, s->mss), limit > under_way ? limit - under_way : 0);
        bool last = s->fin_wanted && n == left;
        if (!n && !last) break;
        if (n && n < left && n < s->mss && under_way) break; // wait until a full one fits
        if (!s->timing && s->nxt == s->top && n) s->timing = true, s->timed_seq = s->nxt + n, s->timed_at = ticks_ms;
        segment(s, s->nxt, ACK | (n == left && n ? PSH : 0) | (last ? FIN : 0), under_way, n);
        s->nxt += n + last;
        if ((int)(s->nxt - s->top) > 0) s->top = s->nxt;
        if (!s->timer) arm(s);
        if (last) break;
    }
    if (s->ack_now) segment(s, s->nxt, ACK, 0, 0);
    if (!s->timer && s->tx_len && !s->window) arm(s); // ask from time to time whether there is room again
}
static void drop(struct sock *s, int err) { // the connection is gone
    s->err = err;
    s->state = CLOSED;
    s->timer = 0;
    s->fin_in = true;
    wakeup(s);
}
static void tcp_open(struct sock *s) {
    s->state = OPEN;
    s->timer = 0;
    s->tries = 0;
    s->tx = kmalloc(TX_SIZE);
    s->room = 4 * MSS;
    s->threshold = 64 << 10;
}
static void tcp_start(struct sock *s) {
    s->mss = MSS;
    s->una = s->nxt = rnd() ^ ticks_ms << 12;
    s->top = s->nxt + 1;
    s->rto = 1000;
    s->rx = kmalloc(RX_SIZE);
}

// ---- TCP: receiving ----------------------------------------------------------------------------
static void acknowledged(struct sock *s, u32 ack, int n, u32 window) {
    u32 k = ack - s->una;
    if (k > s->top - s->una) return; // old, or nonsense
    if (!k) {
        if (n || window != s->window || s->nxt == s->una) { s->window = window; return; }
        if (++s->repeats == 3) { // one got lost, but those behind it arrive
            s->threshold = MAX((s->nxt - s->una) / 2, 2u * MSS);
            s->room = s->threshold;
            segment(s, s->una, ACK, 0, MIN(s->tx_len, s->mss));
        }
        return;
    }
    if (s->timing && (int)(ack - s->timed_seq) >= 0) { // how long the way there and back takes
        int rtt = ticks_ms - s->timed_at, d = rtt - (int)s->srtt;
        if (!s->srtt) s->srtt = MAX(rtt, 1), s->rttvar = rtt / 2;
        else s->srtt += d / 8, s->rttvar += (ABS(d) - (int)s->rttvar) / 4;
        s->rto = CLAMP(s->srtt + 4 * s->rttvar, 200u, 10000u);
        s->timing = false;
    }
    u32 data = MIN(k, s->tx_len);
    if (k > data && s->fin_wanted) s->fin_confirmed = true;
    s->tx_at = (s->tx_at + data) % TX_SIZE;
    s->tx_len -= data;
    s->una = ack;
    if ((int)(s->nxt - ack) < 0) s->nxt = ack;
    s->window = window;
    s->repeats = s->tries = 0;
    s->room = MIN(s->room + (s->room < s->threshold ? data : MAX(1u, MSS * MSS / s->room)), (u32)TX_SIZE);
    if (s->una == s->nxt) s->timer = 0;
    else arm(s);
    wakeup(s);
}
static void read_mss(struct sock *s, const u8 *b, int head) { // from the options of a SYN
    s->mss = 536;
    for (int i = 20; i < head && b[i]; i += b[i] == 1 ? 1 : MAX(b[i + 1], 2)) {
        if (i + 1 >= head) break;
        if (b[i] == 2 && i + 4 <= head) s->mss = CLAMP(get16(b + i + 2), 64, MSS);
    }
}
static void tcp_input(u32 from, u8 *b, int n) {
    int head = (b[12] >> 4) * 4, flags = b[13];
    if (n < 20 || head < 20 || head > n) return;
    u16 far = get16(b), port = get16(b + 2);
    u32 seq = get32(b + 4), ack = get32(b + 8), window = get16(b + 14);
    struct sock *s = NULL, *listener = NULL;
    for (struct sock *i = socks; i; i = i->next) {
        if (i->type != SOCKET_TCP || i->port != port || i->state == CLOSED) continue;
        if (i->state == LISTEN) listener = i;
        else if (i->far.ip == from && i->far.port == far) s = i;
    }
    if (!s && listener && (flags & (SYN | ACK | RST)) == SYN) {
        int waiting = 0;
        for (struct sock *i = socks; i; i = i->next) waiting += i->parent == listener;
        if (waiting >= 16) return; // it will ask again
        s = sock_new(SOCKET_TCP);
        s->state = SYN_RECEIVED;
        s->parent = listener;
        s->port = port;
        s->far = (struct sys_addr){from, far};
        s->rcv_nxt = seq + 1;
        s->window = window;
        tcp_start(s);
        read_mss(s, b, head);
        segment(s, s->una, SYN | ACK, 0, 0);
        arm(s);
        return;
    }
    if (!s) { reset(from, b, n); return; }
    u8 *data = b + head;
    n -= head;
    if (s->state == SYN_SENT) {
        if ((flags & ACK) && ack != s->una + 1) { reset(from, b, n + head); return; }
        if (flags & RST) { if (flags & ACK) drop(s, E_CONNREFUSED); return; }
        if (!(flags & SYN) || !(flags & ACK)) return;
        s->una = s->nxt = ack;
        s->rcv_nxt = seq + 1;
        s->window = window;
        read_mss(s, b, head);
        tcp_open(s);
        segment(s, s->nxt, ACK, 0, 0);
        wakeup(s);
        return;
    }
    int skip = s->rcv_nxt - seq; // what we have already
    if (flags & RST) { if (skip <= 0 && skip > -RX_SIZE) drop(s, E_CONNRESET); return; }
    if (s->state == SYN_RECEIVED) {
        if (flags & SYN) { segment(s, s->una, SYN | ACK, 0, 0); return; }
        if (!(flags & ACK) || ack != s->una + 1) return;
        s->una = s->nxt = ack;
        s->window = window;
        tcp_open(s);
        if (s->parent) wakeup(s->parent);
    }
    if (flags & ACK) acknowledged(s, ack, n, window);
    if (flags & SYN) { s->ack_now = true; n = 0; flags &= ~FIN; }
    if (n || (flags & FIN)) {
        s->ack_now = true;
        if (skip < 0 || skip > n) n = 0, flags &= ~FIN; // something is missing before it, or all of it is old
        else {
            data += skip;
            n -= skip;
            if (s->closed && n) { reset(from, b, head); drop(s, E_CONNRESET); return; } // nobody will read it
            int fits = MIN(n, (int)(RX_SIZE - s->rx_len));
            for (int i = 0; i < fits; i++) s->rx[(s->rx_at + s->rx_len + i) % RX_SIZE] = data[i];
            s->rx_len += fits;
            s->rcv_nxt += fits;
            if (fits < n) flags &= ~FIN;
            // Nearly full: confirm it once there is room again. v86's side ignores the window and never
            // sends anything twice, but it does wait for this.
            if (fits && RX_SIZE - s->rx_len < MSS) s->ack_now = false;
        }
        if ((flags & FIN) && !s->fin_in) s->fin_in = true, s->rcv_nxt++;
        wakeup(s);
    }
    tcp_output(s);
}

// ---- everything that arrives -----------------------------------------------------------------------
static void enqueue(struct sock *s, u32 from, u16 port, const u8 *b, int n) {
    struct datagram *d = s->queued < 32 ? kmalloc_try(sizeof *d + n) : NULL, **p = &s->queue;
    if (!d) return;
    *d = (struct datagram){.from = {from, port}, .n = n};
    memcpy(d->b, b, n);
    while (*p) p = &(*p)->next;
    *p = d;
    s->queued++;
    wakeup(s);
}
void sock_input(int proto, u32 from, u32 to, u8 *b, int n) {
    if (n < 8) return;
    if (proto == IP_TCP) { if (n >= 20 && !transport_checksum(proto, from, to, b, n)) tcp_input(from, b, n); return; }
    if (proto == IP_UDP) {
        int len = get16(b + 4);
        if (len < 8 || len > n || (get16(b + 6) && transport_checksum(proto, from, to, b, len))) return;
        for (struct sock *s = socks; s; s = s->next)
            if (s->type == SOCKET_UDP && s->port == get16(b + 2) && (!s->far.ip || (s->far.ip == from && s->far.port == get16(b)))) { enqueue(s, from, get16(b), b + 8, len - 8); return; }
    }
    if (proto == IP_ICMP && b[0] == 0 && !checksum(b, n, 0))
        for (struct sock *s = socks; s; s = s->next) if (s->type == SOCKET_ICMP && s->port == get16(b + 4)) enqueue(s, from, 0, b, n);
}
bool sock_busy(void) {
    for (struct sock *s = socks; s; s = s->next) if (s->timer || s->deadline || s->over) return true;
    return false;
}
void sock_timers(void) {
    u32 now = ticks_ms;
    for (struct sock *s = socks, *next; s; s = next) {
        next = s->next;
        if (s->deadline && (int)(now - s->deadline) >= 0 && !s->late) s->late = true, wakeup(s);
        if (s->timer && (int)(now - s->timer) >= 0) {
            if (++s->tries > (s->state == OPEN ? 9 : 5)) drop(s, E_TIMEDOUT);
            else {
                s->rto = MIN(s->rto * 2, 10000u);
                s->timing = false;
                arm(s);
                if (s->state == SYN_SENT) segment(s, s->una, SYN, 0, 0);
                else if (s->state == SYN_RECEIVED) segment(s, s->una, SYN | ACK, 0, 0);
                else { // everything from the first missing byte again, slowly
                    s->threshold = MAX((s->nxt - s->una) / 2, 2u * MSS);
                    s->room = MSS;
                    s->nxt = s->una;
                    if (!s->window && s->tx_len) segment(s, s->una, ACK, 0, 1), s->tries = s->closed ? s->tries : MIN(s->tries, 3); // is there room now?
                    else tcp_output(s);
                }
            }
        }
        if (!s->closed || s->type != SOCKET_TCP) { if (s->state != CLOSED || !s->parent) continue; }
        // Nobody holds it any more. Wait for the rest to arrive, then a little for stray packets.
        if (s->state == CLOSED) sock_free(s);
        else if (s->tx_len) s->over = 0;
        else if (!s->over) s->over = (now + 30000) | 1;
        else if ((int)(now - s->over) >= 0) sock_free(s);
        else if (s->fin_confirmed && s->fin_in && !s->lingering) s->lingering = true, s->over = (now + 1000) | 1;
    }
}

// ---- for programs --------------------------------------------------------------------------------------
struct sock *sock_open(int type) { return type >= SOCKET_TCP && type <= SOCKET_ICMP ? sock_new(type) : NULL; }
void sock_close(struct sock *s) {
    s->closed = true;
    if (s->type != SOCKET_TCP || s->state == CLOSED || s->state == SYN_SENT) { sock_free(s); return; }
    if (s->state == LISTEN) {
        for (struct sock *i = socks; i; i = i->next) if (i->parent == s) i->parent = NULL, i->closed = true, i->fin_wanted = true, tcp_output(i);
        sock_free(s);
        return;
    }
    if (s->rx_len) { // it was not read to the end, so tell the other side
        segment(s, s->nxt, RST | ACK, 0, 0);
        sock_free(s);
        return;
    }
    s->fin_wanted = true;
    tcp_output(s);
    net_wake();
}
int sock_connect(struct sock *s, u32 ip, u16 port) {
    if (s->type != SOCKET_TCP) {
        s->far = (struct sys_addr){ip, port};
        if (!s->port) s->port = free_port(s->type);
        return 0;
    }
    if (s->state == CLOSED && !s->rx) { // not begun yet
        s->far = (struct sys_addr){ip, port};
        if (!s->port) s->port = free_port(s->type);
        if (!ip_source(ip)) return -E_NETDOWN;
        tcp_start(s);
        s->state = SYN_SENT;
        segment(s, s->una, SYN, 0, 0);
        arm(s);
        net_wake();
    } else if (s->state == OPEN) return -E_ISCONN;
    while (s->state == SYN_SENT) if (!wait_sock(s)) return waited(s, -E_RESTART);
    int err = s->err;
    s->err = 0;
    return waited(s, s->state == OPEN ? 0 : err ? -err : -E_INVAL);
}
int sock_bind(struct sock *s, u16 port) {
    if (s->port) return -E_INVAL;
    if (port && port_used(s->type, port)) return -E_ADDRINUSE;
    s->port = port ? port : free_port(s->type);
    return 0;
}
int sock_listen(struct sock *s) {
    if (s->type != SOCKET_TCP || s->state != CLOSED || s->rx) return -E_INVAL;
    if (!s->port) s->port = free_port(s->type);
    s->state = LISTEN;
    return 0;
}
int sock_accept(struct sock *s, struct sock **out) {
    if (s->state != LISTEN) return -E_INVAL;
    for (;;) {
        struct sock *found = NULL; // the oldest is the last in the list
        for (struct sock *i = socks; i; i = i->next) if (i->parent == s && i->state == OPEN) found = i;
        if (found) { found->parent = NULL; *out = found; return waited(s, 0); }
        if (!wait_sock(s)) return waited(s, -E_RESTART);
    }
}
int sock_send(struct sock *s, const u8 *b, u32 n, const struct sys_addr *to) {
    if (s->type != SOCKET_TCP) {
        u8 p[1480];
        struct sys_addr far = to && to->ip ? *to : s->far;
        if (!far.ip) return -E_NOTCONN;
        if (n > sizeof p - 8 || (s->type == SOCKET_ICMP && n < 8)) return -E_INVAL;
        if (!s->port) s->port = free_port(s->type);
        if (s->type == SOCKET_ICMP) { // a whole message; the kernel only signs it
            memcpy(p, b, n);
            put16(p + 2, 0);
            put16(p + 4, s->port);
            put16(p + 2, checksum(p, n, 0));
            return ip_send(IP_ICMP, far.ip, p, n) ? (int)n : -E_NETDOWN;
        }
        put16(p, s->port);
        put16(p + 2, far.port);
        put16(p + 4, n + 8);
        put16(p + 6, 0);
        memcpy(p + 8, b, n);
        u16 sum = transport_checksum(IP_UDP, ip_source(far.ip), far.ip, p, n + 8);
        put16(p + 6, sum ? sum : 0xffff);
        return ip_send(IP_UDP, far.ip, p, n + 8) ? (int)n : -E_NETDOWN;
    }
    if (s->state == SYN_SENT || s->state == LISTEN || (s->state == CLOSED && !s->rx)) return -E_NOTCONN;
    u32 done = 0;
    while (done < n) {
        if (s->state != OPEN || s->fin_wanted) {
            if (current->proc) proc_signal(current->proc, SIG_PIPE);
            return done ? (int)done : -E_PIPE;
        }
        u32 k = MIN(n - done, TX_SIZE - s->tx_len);
        if (!k) { if (!wait_sock(s)) return waited(s, done ? (int)done : -E_RESTART); continue; }
        for (u32 i = 0; i < k; i++) s->tx[(s->tx_at + s->tx_len + i) % TX_SIZE] = b[done + i];
        s->tx_len += k;
        done += k;
        tcp_output(s);
    }
    net_wake();
    return waited(s, done);
}
int sock_receive(struct sock *s, u8 *b, u32 n, struct sys_addr *from) {
    if (s->type != SOCKET_TCP) {
        while (!s->queue) if (!wait_sock(s)) return waited(s, -E_RESTART);
        struct datagram *d = s->queue;
        n = MIN(n, (u32)d->n);
        memcpy(b, d->b, n);
        if (from) *from = d->from;
        s->queue = d->next;
        s->queued--;
        kfree(d);
        return waited(s, n);
    }
    if (s->state == SYN_SENT || s->state == LISTEN || (s->state == CLOSED && !s->rx)) return -E_NOTCONN;
    while (!s->rx_len) {
        if (s->err) { int e = s->err; s->err = 0; return waited(s, -e); }
        if (s->fin_in) return waited(s, 0);
        if (!wait_sock(s)) return waited(s, -E_RESTART);
    }
    bool was_full = RX_SIZE - s->rx_len < 2 * MSS;
    n = MIN(n, s->rx_len);
    for (u32 i = 0; i < n; i++) b[i] = s->rx[(s->rx_at + i) % RX_SIZE];
    s->rx_at = (s->rx_at + n) % RX_SIZE;
    s->rx_len -= n;
    if (from) *from = s->far;
    if (was_full && s->state == OPEN && RX_SIZE - s->rx_len >= 2 * MSS) segment(s, s->nxt, ACK, 0, 0); // go on
    return waited(s, n);
}
int sock_option(struct sock *s, int what, u32 v) {
    if (what == SOCK_TIMEOUT) { s->timeout = v; return 0; }
    if (what == SOCK_FINISH) {
        if (s->type != SOCKET_TCP || s->state != OPEN) return -E_NOTCONN;
        s->fin_wanted = true;
        tcp_output(s);
        return 0;
    }
    return -E_INVAL;
}
void sock_names(struct sock *s, struct sys_addr out[2]) {
    out[0] = (struct sys_addr){s->far.ip ? ip_source(s->far.ip) : net.ip, s->port};
    out[1] = s->far;
}

// ---- /proc/net ----------------------------------------------------------------------------------------------
#define IP(a) (a) >> 24, (a) >> 16 & 255, (a) >> 8 & 255, (a) & 255
int gen_net(char *b, int cap) {
    static const char *const states[] = {"closed", "listening", "connecting", "answering", "open"}, *const types[] = {"", "tcp", "udp", "icmp"};
    int n = snprintf(b, cap, "link %s\nmac %02x:%02x:%02x:%02x:%02x:%02x\naddress %u.%u.%u.%u\nmask %u.%u.%u.%u\ngateway %u.%u.%u.%u\ndns %u.%u.%u.%u\n"
                             "received %u packets, %u bytes\nsent %u packets, %u bytes\nhost %s\n", net.up ? "up" : "down",
                     net_mac[0], net_mac[1], net_mac[2], net_mac[3], net_mac[4], net_mac[5], IP(net.ip), IP(net.mask), IP(net.gateway), IP(net.dns),
                     net.received, net.received_bytes, net.sent, net.sent_bytes, host_present ? "page" : "none");
    for (struct sock *s = socks; s && n < cap - 120; s = s->next)
        n += snprintf(b + n, cap - n, "%s %u %u.%u.%u.%u:%u %s\n", types[s->type], s->port, IP(s->far.ip), s->far.port,
                      s->type != SOCKET_TCP ? "-" : s->closed ? "closing" : states[s->state]);
    return n;
}
