#ifndef WASTE_NETINET_ICMP6_H
#define WASTE_NETINET_ICMP6_H

#include <stdint.h>

#define ICMP6_ECHO_REQUEST 128
#define ICMP6_ECHO_REPLY 129
struct icmp6_hdr {
  uint8_t icmp6_type;
  uint8_t icmp6_code;
  uint16_t icmp6_cksum;
  uint16_t icmp6_id;
  uint16_t icmp6_seq;
};

#endif
