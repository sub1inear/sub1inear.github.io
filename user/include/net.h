/* The network. Addresses are plain numbers: 10.0.0.1 is 0x0a000001.
   A connection is a file: read, write and close it like any other. */
#ifndef _NET_H
#define _NET_H
#include <stddef.h>
struct net_addr { unsigned ip, port; };
int net_lookup(const char *name, unsigned *ip); /* a name or 1.2.3.4; -1 and errno if there is none */
char *net_name(unsigned ip);                    /* as text, valid until the next call */
int net_info(const char *key, char *value, size_t size); /* a line of /proc/net, such as "address" */
int tcp_connect(const char *host, int port);
int tcp_listen(int port);
int tcp_accept(int fd, struct net_addr *from); /* from may be NULL */
int udp_open(int port); /* 0: any */
int icmp_open(void);
int net_send(int fd, const void *p, size_t n, struct net_addr to);
int net_receive(int fd, void *p, size_t n, struct net_addr *from);
int net_timeout(int fd, unsigned ms); /* fail with ETIMEDOUT rather than wait longer; 0: wait forever */
int net_finish(int fd);               /* nothing more to send, but keep listening */
#endif
