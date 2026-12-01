/* netdb.c — Network database stubs for the WASTE guest libc. */

#include "include/helper.h"
#include <netdb.h>
#include <sys/socket.h>
#include <net/if.h>

struct addrinfo;

extern char *number_text(const char*prefix,i32 number);

i32 getaddrinfo(const char*node,const char*service,const struct addrinfo*hints,struct addrinfo**result){(void)node;(void)service;(void)hints;if(result)*result=0;return-4;}
i32 getnameinfo(const struct sockaddr*address,socklen_t address_length,char*host,socklen_t host_length,char*service,socklen_t service_length,i32 flags){(void)address;(void)address_length;(void)flags;if(host&&host_length)host[0]=0;if(service&&service_length)service[0]=0;return-2;}
unsigned int if_nametoindex(const char *name) { (void)name; return 0; }
void freeaddrinfo(struct addrinfo*result){(void)result;}
char *gai_strerror(i32 error){return number_text("address error ",error);}
