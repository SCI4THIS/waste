#ifndef WASTE_SYS_IPC_H
#define WASTE_SYS_IPC_H
#include <sys/types.h>
#include <waste/abi/message.h>

#define IPC_PRIVATE ((key_t)0)
#define IPC_CREAT WASTE_IPC_CREAT
#define IPC_EXCL WASTE_IPC_EXCL
#define IPC_NOWAIT WASTE_IPC_NOWAIT
#define IPC_RMID WASTE_IPC_RMID
#define IPC_SET WASTE_IPC_SET
#define IPC_STAT WASTE_IPC_STAT

struct ipc_perm {
    key_t __key;
    uid_t uid, gid, cuid, cgid;
    mode_t mode;
    unsigned int __reserved[2];
};

#ifdef __cplusplus
extern "C" {
#endif
key_t ftok(const char *, int);
#ifdef __cplusplus
}
#endif
#endif
