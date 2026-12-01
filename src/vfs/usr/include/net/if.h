#ifndef WASTE_NET_IF_H
#define WASTE_NET_IF_H

#include <stddef.h>
#include <sys/socket.h>
#include <netinet/in_systm.h>

#define IFNAMSIZ 16
#define IF_NAMESIZE IFNAMSIZ
#define IFF_UP 0x0001
#define IFF_BROADCAST 0x0002
#define IFF_LOOPBACK 0x0008
#define IFF_POINTOPOINT 0x0010
#define IFF_RUNNING 0x0040
#define IFF_MULTICAST 0x1000

struct ifreq {
  char ifr_name[IFNAMSIZ];
  union {
    struct sockaddr ifru_addr;
    short ifru_flags;
    int ifru_index;
    int ifru_mtu;
    unsigned char ifru_hwaddr[24];
  } ifr_ifru;
};
#define ifr_addr ifr_ifru.ifru_addr
#define ifr_broadaddr ifr_ifru.ifru_addr
#define ifr_netmask ifr_ifru.ifru_addr
#define ifr_flags ifr_ifru.ifru_flags
#define ifr_index ifr_ifru.ifru_index
#define ifr_mtu ifr_ifru.ifru_mtu
#define ifr_hwaddr ifr_ifru.ifru_hwaddr

struct ifconf { int ifc_len; union { char *ifcu_buf; struct ifreq *ifcu_req; } ifc_ifcu; };
#define ifc_buf ifc_ifcu.ifcu_buf
#define ifc_req ifc_ifcu.ifcu_req

unsigned int if_nametoindex(const char *);

#endif
