#ifndef WASTE_NETINET_IP_ICMP_H
#define WASTE_NETINET_IP_ICMP_H

#include <stdint.h>

#define ICMP_ECHOREPLY 0
#define ICMP_ECHO 8
#define ICMP_MINLEN 8
struct icmp {
  uint8_t icmp_type;
  uint8_t icmp_code;
  uint16_t icmp_cksum;
  uint16_t icmp_id;
  uint16_t icmp_seq;
  unsigned char icmp_data[1];
};

#endif
