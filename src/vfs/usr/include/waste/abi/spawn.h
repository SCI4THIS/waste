#ifndef WASTE_ABI_SPAWN_H
#define WASTE_ABI_SPAWN_H

/* spawn_v1(request, bytes, pid_output)->i32 returns zero or negative errno.
 * Twenty LE32 words: version, flags, path, argv, envp, actions, action_count,
 * pgroup, four signal-default words, four signal-mask words, four reserved.
 * Each action is six LE32 words: operation, target_fd, source_fd, open_flags,
 * mode, path. All inputs are copied before yielding; pointers are guest u32s. */
#define WASTE_SPAWN_VERSION 1
#define WASTE_SPAWN_BYTES 80
#define WASTE_SPAWN_ACTION_BYTES 24
#define WASTE_SPAWN_ACTION_MAX 128
#define WASTE_SPAWN_CLOSE 1
#define WASTE_SPAWN_DUP2 2
#define WASTE_SPAWN_OPEN 3
#define WASTE_SPAWN_RESETIDS 0x01
#define WASTE_SPAWN_SETPGROUP 0x02
#define WASTE_SPAWN_SETSIGDEF 0x04
#define WASTE_SPAWN_SETSIGMASK 0x08
#define WASTE_SPAWN_SETSCHEDPARAM 0x10
#define WASTE_SPAWN_SETSCHEDULER 0x20
#define WASTE_SPAWN_USEVFORK 0x40
#define WASTE_SPAWN_SUPPORTED_FLAGS 0x4f
#define WASTE_SPAWN_KNOWN_FLAGS 0x7f
#endif
