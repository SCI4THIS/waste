#ifndef WASTE_NETINET_IP_H
#define WASTE_NETINET_IP_H

#include <netinet/in.h>

struct ip {
  unsigned char ip_hl:4;
  unsigned char ip_v:4;
  unsigned char ip_tos;
  uint16_t ip_len;
  uint16_t ip_id;
  uint16_t ip_off;
  unsigned char ip_ttl;
  unsigned char ip_p;
  uint16_t ip_sum;
  struct in_addr ip_src;
  struct in_addr ip_dst;
};

#endif
