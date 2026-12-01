#ifndef WASTE_SYS_UTSNAME_H
#define WASTE_SYS_UTSNAME_H

/* The guest identifies its own OS/architecture, independently of its host. */
#define WASTE_UTSNAME_FIELD_BYTES 256
struct utsname {
  char sysname[WASTE_UTSNAME_FIELD_BYTES];
  char nodename[WASTE_UTSNAME_FIELD_BYTES];
  char release[WASTE_UTSNAME_FIELD_BYTES];
  char version[WASTE_UTSNAME_FIELD_BYTES];
  char machine[WASTE_UTSNAME_FIELD_BYTES];
};

#ifdef __cplusplus
extern "C" {
#endif
int uname(struct utsname *);
#ifdef __cplusplus
}
#endif

#endif
