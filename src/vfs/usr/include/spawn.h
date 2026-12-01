#ifndef WASTE_SPAWN_H
#define WASTE_SPAWN_H

#include <waste/abi/spawn.h>

#include <sched.h>
#include <sys/select.h>
#include <sys/types.h>

/* Opaque libc objects; the engine receives only the versioned pointer-free
 * scalar layout and copied guest inputs described in waste/abi/spawn.h. */
typedef struct {
  short _flags;
  pid_t _pgrp;
  sigset_t _sd;
  sigset_t _ss;
  struct sched_param _sp;
  int _policy;
  int _reserved[8];
} posix_spawnattr_t;

typedef struct {
  int _allocated;
  int _used;
  void *_actions;
  int __reserved[8];
} posix_spawn_file_actions_t;

#define POSIX_SPAWN_RESETIDS WASTE_SPAWN_RESETIDS
#define POSIX_SPAWN_SETPGROUP WASTE_SPAWN_SETPGROUP
#define POSIX_SPAWN_SETSIGDEF WASTE_SPAWN_SETSIGDEF
#define POSIX_SPAWN_SETSIGMASK WASTE_SPAWN_SETSIGMASK
#define POSIX_SPAWN_SETSCHEDPARAM WASTE_SPAWN_SETSCHEDPARAM
#define POSIX_SPAWN_SETSCHEDULER WASTE_SPAWN_SETSCHEDULER
#define POSIX_SPAWN_USEVFORK WASTE_SPAWN_USEVFORK

#ifdef __cplusplus
extern "C" {
#endif

int posix_spawn(pid_t *, const char *, const posix_spawn_file_actions_t *,
                const posix_spawnattr_t *, char *const [], char *const []);
int posix_spawnp(pid_t *, const char *, const posix_spawn_file_actions_t *,
                 const posix_spawnattr_t *, char *const [], char *const []);
int posix_spawnattr_init(posix_spawnattr_t *);
int posix_spawnattr_destroy(posix_spawnattr_t *);
int posix_spawnattr_setflags(posix_spawnattr_t *, short);
int posix_spawnattr_getflags(const posix_spawnattr_t *, short *);
int posix_spawnattr_setsigdefault(posix_spawnattr_t *, const sigset_t *);
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *, sigset_t *);
int posix_spawnattr_setsigmask(posix_spawnattr_t *, const sigset_t *);
int posix_spawnattr_getsigmask(const posix_spawnattr_t *, sigset_t *);
int posix_spawnattr_setpgroup(posix_spawnattr_t *, pid_t);
int posix_spawnattr_getpgroup(const posix_spawnattr_t *, pid_t *);
int posix_spawn_file_actions_init(posix_spawn_file_actions_t *);
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *);
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *, int);
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *, int, int);
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *, int,
                                      const char *, int, mode_t);

#ifdef __cplusplus
}
#endif

#endif
