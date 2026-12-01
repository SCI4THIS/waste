#ifndef WASTE_SYS_UN_H
#define WASTE_SYS_UN_H

#include <stddef.h>
#include <string.h>
#include <sys/socket.h>

#define UNIX_PATH_MAX 108
struct sockaddr_un {
  sa_family_t sun_family;
  char sun_path[UNIX_PATH_MAX];
};

#define SUN_LEN(address) \
  ((socklen_t)(offsetof(struct sockaddr_un, sun_path) + \
               strnlen((address)->sun_path, sizeof((address)->sun_path))))

#endif
