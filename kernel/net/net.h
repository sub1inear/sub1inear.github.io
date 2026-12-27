// Shared by the parts of the network stack. Addresses and ports are plain
// numbers here (10.0.0.1 is 0x0a000001) and only turned around in packets.
#pragma once

extern u8 net_mac[6];
bool card_init(void), card_pending(void);
void card_send(const u8 *b, int n), net_wake(void);
int card_receive(u8 *b, int cap); // one packet, or 0

enum { IP_ICMP = 1, IP_TCP = 6, IP_UDP = 17 };
struct net_info { u32 ip, mask, gateway, dns; bool up; u32 sent, received, sent_bytes, received_bytes; };
extern struct net_info net;
bool ip_send(int proto, u32 to, const u8 *body, int n); // false: there is no way to it
u32 ip_source(u32 to); // the address of ours that it would come from
u16 checksum(const u8 *b, int n, u32 sum), transport_checksum(int proto, u32 from, u32 to, const u8 *b, int n);
void sock_input(int proto, u32 from, u32 to, u8 *b, int n), sock_timers(void);
bool sock_busy(void); // is any timer running?

static inline u16 get16(const u8 *b) { return b[0] << 8 | b[1]; }
static inline u32 get32(const u8 *b) { return (u32)get16(b) << 16 | get16(b + 2); }
static inline void put16(u8 *b, u32 v) { b[0] = v >> 8; b[1] = v; }
static inline void put32(u8 *b, u32 v) { put16(b, v >> 16); put16(b + 2, v); }
