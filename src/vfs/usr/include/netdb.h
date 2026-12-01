#ifndef WASTE_NETDB_H
#define WASTE_NETDB_H

#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

struct servent {
  char *s_name;
  char **s_aliases;
  int s_port;
  char *s_proto;
};

struct servent *getservent(void);
void setservent(int);
void endservent(void);

struct addrinfo {
  int ai_flags;
  int ai_family;
  int ai_socktype;
  int ai_protocol;
  unsigned int ai_addrlen;
  struct sockaddr *ai_addr;
  char *ai_canonname;
  struct addrinfo *ai_next;
};

#define AI_CANONNAME 0x0002
#define AI_PASSIVE 0x0001
#define AI_NUMERICSERV 0x0400
#define AI_V4MAPPED 0x0008
#define AI_ALL 0x0010
#define EAI_BADFLAGS (-1)
#define EAI_NONAME (-2)
#define EAI_AGAIN (-3)
#define EAI_FAIL (-4)
#define EAI_MEMORY (-10)
#define NI_NOFQDN 0x01
#define NI_NUMERICHOST 0x02
#define NI_NAMEREQD 0x04
#define NI_NUMERICSERV 0x08
#define NI_DGRAM 0x10

int getaddrinfo(const char *, const char *, const struct addrinfo *,
                struct addrinfo **);
int getnameinfo(const struct sockaddr *, socklen_t, char *, socklen_t,
                char *, socklen_t, int);
void freeaddrinfo(struct addrinfo *);
char *gai_strerror(int);

#ifdef __cplusplus
}
#endif

#endif
