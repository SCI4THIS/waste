#ifndef WASTE_SYS_SIGINFO_H
#define WASTE_SYS_SIGINFO_H

#include <sys/types.h>

typedef struct {
  int si_signo;
  int si_errno;
  int si_code;
  pid_t si_pid;
  uid_t si_uid;
  int si_status;
  int si_reserved[26];
} siginfo_t;

#define SI_USER 0
#define SI_KERNEL 128
#define SI_TKILL (-6)
#define CLD_EXITED 1
#define CLD_KILLED 2
#define CLD_DUMPED 3

#endif
