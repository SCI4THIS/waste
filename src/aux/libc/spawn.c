#include <spawn.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

#define SPAWN_ATTR_MAGIC 0x57534131
#define SPAWN_ACTION_MAGIC 0x57534631
typedef struct {
    uint32_t operation;
    int fd, source, flags;
    uint32_t mode;
    char *path;
} spawn_action;
_Static_assert(sizeof(spawn_action) == WASTE_SPAWN_ACTION_BYTES, "spawn action wire layout");
_Static_assert(sizeof(sigset_t) == 16 && sizeof(pid_t) == 4, "spawn scalar layouts");
extern int waste_kernel_spawn_v1(const uint32_t *, uint32_t, pid_t *)
    __attribute__((import_module("waste_kernel"), import_name("spawn_v1")));

static int valid_attr(const posix_spawnattr_t *attr) {
    if (!attr || attr->_reserved[0] != SPAWN_ATTR_MAGIC) return 0;
    for (unsigned i = 1; i < 8; i++) if (attr->_reserved[i]) return 0;
    return 1;
}
static int valid_actions(const posix_spawn_file_actions_t *actions) {
    if (!actions || actions->__reserved[0] != SPAWN_ACTION_MAGIC ||
        actions->_allocated < 0 || actions->_allocated > WASTE_SPAWN_ACTION_MAX ||
        actions->_used < 0 || actions->_used > actions->_allocated ||
        (actions->_allocated && !actions->_actions)) return 0;
    for (unsigned i = 1; i < 8; i++) if (actions->__reserved[i]) return 0;
    return 1;
}
int posix_spawnattr_init(posix_spawnattr_t *attr) {
    if (!attr) return EINVAL;
    *attr = (posix_spawnattr_t){0}; attr->_reserved[0] = SPAWN_ATTR_MAGIC;
    return 0;
}
int posix_spawnattr_destroy(posix_spawnattr_t *attr) {
    if (!valid_attr(attr)) return EINVAL;
    *attr = (posix_spawnattr_t){0}; return 0;
}
int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags) {
    if (!valid_attr(attr) || ((unsigned short)flags & ~WASTE_SPAWN_KNOWN_FLAGS)) return EINVAL;
    if ((unsigned short)flags & ~WASTE_SPAWN_SUPPORTED_FLAGS) return ENOSYS;
    attr->_flags = flags; return 0;
}
int posix_spawnattr_getflags(const posix_spawnattr_t *attr, short *flags) {
    if (!valid_attr(attr) || !flags) return EINVAL;
    *flags = attr->_flags; return 0;
}
int posix_spawnattr_setpgroup(posix_spawnattr_t *attr, pid_t group) {
    if (!valid_attr(attr) || group < 0) return EINVAL;
    attr->_pgrp = group; return 0;
}
int posix_spawnattr_getpgroup(const posix_spawnattr_t *attr, pid_t *group) {
    if (!valid_attr(attr) || !group) return EINVAL;
    *group = attr->_pgrp; return 0;
}
int posix_spawnattr_setsigdefault(posix_spawnattr_t *attr, const sigset_t *set) {
    if (!valid_attr(attr) || !set) return EINVAL;
    attr->_sd = *set; return 0;
}
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *attr, sigset_t *set) {
    if (!valid_attr(attr) || !set) return EINVAL;
    *set = attr->_sd; return 0;
}
int posix_spawnattr_setsigmask(posix_spawnattr_t *attr, const sigset_t *set) {
    if (!valid_attr(attr) || !set) return EINVAL;
    attr->_ss = *set; return 0;
}
int posix_spawnattr_getsigmask(const posix_spawnattr_t *attr, sigset_t *set) {
    if (!valid_attr(attr) || !set) return EINVAL;
    *set = attr->_ss; return 0;
}
int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions) {
    if (!actions) return EINVAL;
    *actions = (posix_spawn_file_actions_t){0}; actions->__reserved[0] = SPAWN_ACTION_MAGIC;
    return 0;
}
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *actions) {
    int saved = errno;
    if (!valid_actions(actions)) return EINVAL;
    spawn_action *items = actions->_actions;
    for (int i = 0; i < actions->_used; i++) free(items[i].path);
    free(items); *actions = (posix_spawn_file_actions_t){0};
    errno = saved; return 0;
}
static int add_action(posix_spawn_file_actions_t *actions, uint32_t operation,
        int fd, int source, const char *path, int flags, mode_t mode) {
    int saved = errno, result = 0;
    if (!valid_actions(actions)) return EINVAL;
    int limit = getdtablesize();
    errno = saved;
    if (limit < 0) return EIO;
    if (fd < 0 || fd >= limit || (operation == WASTE_SPAWN_DUP2 && (source < 0 || source >= limit)))
        return EBADF;
    if (actions->_used == WASTE_SPAWN_ACTION_MAX) return ENOMEM;
    char *copy = NULL;
    if (path) {
        size_t size = strnlen(path, PATH_MAX);
        if (size == PATH_MAX) return ENAMETOOLONG;
        copy = malloc(size + 1);
        if (!copy) { errno = saved; return ENOMEM; }
        memcpy(copy, path, size + 1);
    }
    if (actions->_used == actions->_allocated) {
        int capacity = actions->_allocated ? actions->_allocated * 2 : 4;
        if (capacity > WASTE_SPAWN_ACTION_MAX) capacity = WASTE_SPAWN_ACTION_MAX;
        void *grown = realloc(actions->_actions, (size_t)capacity * sizeof(spawn_action));
        if (!grown) { free(copy); result = ENOMEM; }
        else { actions->_actions = grown; actions->_allocated = capacity; }
    }
    if (!result) ((spawn_action *)actions->_actions)[actions->_used++] = (spawn_action){operation, fd, source, flags, mode, copy};
    errno = saved; return result;
}
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *actions, int fd) {
    return add_action(actions, WASTE_SPAWN_CLOSE, fd, 0, NULL, 0, 0);
}
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *actions, int source, int target) {
    return add_action(actions, WASTE_SPAWN_DUP2, target, source, NULL, 0, 0);
}
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *actions, int fd, const char *path, int flags, mode_t mode) {
    if (!path) return EINVAL;
    return add_action(actions, WASTE_SPAWN_OPEN, fd, 0, path, flags, mode);
}
int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
        const posix_spawnattr_t *attr, char *const argv[], char *const envp[]) {
    int saved = errno;
    if (!path) return EFAULT;
    if ((attr && !valid_attr(attr)) || (actions && !valid_actions(actions))) return EINVAL;
    uint32_t request[WASTE_SPAWN_BYTES / 4] = {WASTE_SPAWN_VERSION, attr ? (unsigned short)attr->_flags : 0,
        (uint32_t)(uintptr_t)path, (uint32_t)(uintptr_t)argv, (uint32_t)(uintptr_t)envp,
        actions ? (uint32_t)(uintptr_t)actions->_actions : 0, actions ? (uint32_t)actions->_used : 0,
        attr ? (uint32_t)attr->_pgrp : 0};
    if (attr) { memcpy(request + 8, &attr->_sd, 16); memcpy(request + 12, &attr->_ss, 16); }
    int status = waste_kernel_spawn_v1(request, sizeof(request), pid);
    errno = saved;
    return status < 0 ? -status : status ? EIO : 0;
}
int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *actions,
        const posix_spawnattr_t *attr, char *const argv[], char *const envp[]) {
    int saved = errno;
    if (!file) return EFAULT;
    if (!*file) return ENOENT;
    if (strchr(file, '/')) return posix_spawn(pid, file, actions, attr, argv, envp);
    size_t size = strnlen(file, PATH_MAX);
    if (size == PATH_MAX) return ENAMETOOLONG;
    const char *path = getenv("PATH");
    if (!path) path = "/bin:/usr/bin";
    int denied = 0, result = ENOENT;
    do {
        const char *end = strchr(path, ':');
        size_t prefix = end ? (size_t)(end - path) : strlen(path);
        char candidate[PATH_MAX];
        if (prefix && prefix >= sizeof(candidate) - size - 1) result = ENAMETOOLONG;
        else {
            if (prefix) { memcpy(candidate, path, prefix); candidate[prefix++] = '/'; }
            memcpy(candidate + prefix, file, size + 1);
            result = posix_spawn(pid, candidate, actions, attr, argv, envp);
            if (result == EACCES) denied = 1;
            else if (result != ENOENT && result != ENOTDIR) break;
        }
        if (!end) { if (denied) result = EACCES; break; }
        path = end + 1;
    } while (1);
    errno = saved; return result;
}
