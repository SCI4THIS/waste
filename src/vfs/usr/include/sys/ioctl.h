#ifndef WASTE_SYS_IOCTL_H
#define WASTE_SYS_IOCTL_H

#include <stddef.h>

#define TIOCGWINSZ 0x5413u
#define TIOCSWINSZ 0x5414u
#define FIONREAD 0x541bu
#define SIOCGIFCONF 0x8912u
#define SIOCGIFFLAGS 0x8913u
#define SIOCGIFBRDADDR 0x8919u
#define SIOCGIFNETMASK 0x891bu
#define SIOCGIFMTU 0x8921u
#define SIOCGIFHWADDR 0x8927u
#define SIOCGIFINDEX 0x8933u
#define SIOCGIFCOUNT 0x8938u

typedef struct winsize {
  unsigned short ws_row;
  unsigned short ws_col;
  unsigned short ws_xpixel;
  unsigned short ws_ypixel;
} waste_winsize;

#ifdef __cplusplus
extern "C" {
#endif

int ioctl(int descriptor, unsigned int request, ...);

#ifdef __cplusplus
}
#endif

#endif
