#ifndef _NETINET_IN_H_INCLUDED
#define _NETINET_IN_H_INCLUDED
#include <_qnx_open.h>
#include <sys/types.h>
#include <sys/socket.h>
__BEGIN_DECLS
typedef _Uint16t in_port_t;
typedef _Uint32t in_addr_t;
struct in_addr { in_addr_t s_addr; };
struct sockaddr_in { _Uint8t sin_len; sa_family_t sin_family; in_port_t sin_port; struct in_addr sin_addr; _Int8t sin_zero[8]; };
struct in6_addr { _Uint8t s6_addr[16]; };
struct sockaddr_in6 { _Uint8t sin6_len; sa_family_t sin6_family; in_port_t sin6_port; _Uint32t sin6_flowinfo; struct in6_addr sin6_addr; _Uint32t sin6_scope_id; };
#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define IPPROTO_IPV6 41
#define INADDR_ANY ((in_addr_t)0x00000000)
#define INADDR_BROADCAST ((in_addr_t)0xffffffff)
#define INADDR_LOOPBACK ((in_addr_t)0x7f000001)
#define INADDR_NONE ((in_addr_t)0xffffffff)
#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46
static __inline__ _Uint16t htons(_Uint16t x) {
  return (_Uint16t)((x << 8) | (x >> 8));
}
static __inline__ _Uint16t ntohs(_Uint16t x) { return htons(x); }
static __inline__ _Uint32t htonl(_Uint32t x) {
  return ((x & 0xffU) << 24) | ((x & 0xff00U) << 8) |
         ((x >> 8) & 0xff00U) | ((x >> 24) & 0xffU);
}
static __inline__ _Uint32t ntohl(_Uint32t x) { return htonl(x); }
__END_DECLS
#endif
