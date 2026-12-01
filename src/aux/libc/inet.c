#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;

static int parse_ipv4(const char *text, unsigned char output[4]) {
  for (unsigned part = 0; part < 4; ++part) {
    if (*text < '0' || *text > '9') return 0;
    unsigned value = 0;
    do {
      value = value * 10 + (unsigned)(*text++ - '0');
      if (value > 255) return 0;
    } while (*text >= '0' && *text <= '9');
    output[part] = (unsigned char)value;
    if (part == 3) return *text == '\0';
    if (*text++ != '.') return 0;
  }
  return 0;
}

static int parse_ipv6(const char *text, unsigned char output[16]) {
  unsigned char bytes[16] = {0};
  int groups = 0;
  int compressed_at = -1;
  const char *cursor = text;

  if (*cursor == ':') {
    if (cursor[1] != ':') return 0;
    compressed_at = 0;
    cursor += 2;
    if (!*cursor) {
      for (int i = 0; i < 16; ++i) output[i] = 0;
      return 1;
    }
  }

  while (*cursor) {
    if (groups >= 8) return 0;
    const char *start = cursor;
    while (*cursor && *cursor != ':' && *cursor != '.') cursor++;
    if (*cursor == '.') {
      if (groups > 6 || !parse_ipv4(start, bytes + groups * 2)) return 0;
      groups += 2;
      cursor = start;
      while (*cursor) cursor++;
      break;
    }
    unsigned digits = (unsigned)(cursor - start);
    if (!digits || digits > 4) return 0;
    unsigned value = 0;
    for (unsigned i = 0; i < digits; ++i) {
      unsigned char c = (unsigned char)start[i];
      unsigned nibble;
      if (c >= '0' && c <= '9') nibble = c - '0';
      else if (c >= 'a' && c <= 'f') nibble = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') nibble = c - 'A' + 10;
      else return 0;
      value = (value << 4) | nibble;
    }
    bytes[groups * 2] = (unsigned char)(value >> 8);
    bytes[groups * 2 + 1] = (unsigned char)value;
    groups++;
    if (!*cursor) break;
    if (cursor[1] == ':') {
      if (compressed_at >= 0) return 0;
      compressed_at = groups;
      cursor += 2;
      if (!*cursor) break;
    } else {
      cursor++;
      if (!*cursor) return 0;
    }
  }

  if (compressed_at >= 0) {
    unsigned zeros = 8u - (unsigned)groups;
    if (!zeros) return 0;
    unsigned tail_groups = (unsigned)groups - (unsigned)compressed_at;
    for (unsigned i = tail_groups; i > 0; --i) {
      bytes[((unsigned)compressed_at + zeros + i - 1) * 2] =
          bytes[((unsigned)compressed_at + i - 1) * 2];
      bytes[((unsigned)compressed_at + zeros + i - 1) * 2 + 1] =
          bytes[((unsigned)compressed_at + i - 1) * 2 + 1];
    }
    for (unsigned i = 0; i < zeros * 2; ++i)
      bytes[(unsigned)compressed_at * 2 + i] = 0;
  } else if (groups != 8) {
    return 0;
  }
  for (int i = 0; i < 16; ++i) output[i] = bytes[i];
  return 1;
}

int inet_pton(int family, const char *text, void *address) {
  if (!text || !address) {
    errno = EFAULT;
    return -1;
  }
  if (family == AF_INET) {
    unsigned char bytes[4];
    if (!parse_ipv4(text, bytes)) return 0;
    for (unsigned i = 0; i < 4; ++i) ((unsigned char *)address)[i] = bytes[i];
    return 1;
  }
  if (family == AF_INET6) {
    unsigned char bytes[16];
    if (!parse_ipv6(text, bytes)) return 0;
    for (unsigned i = 0; i < 16; ++i) ((unsigned char *)address)[i] = bytes[i];
    return 1;
  }
  errno = EAFNOSUPPORT;
  return -1;
}
