#ifndef WASTE_SYS_MSG_H
#define WASTE_SYS_MSG_H
#include <sys/ipc.h>
#include <stddef.h>

typedef unsigned long msgqnum_t;
typedef unsigned long msglen_t;
#define MSG_NOERROR WASTE_MSG_NOERROR

struct msqid_ds {
    struct ipc_perm msg_perm;
    time_t msg_stime, msg_rtime, msg_ctime;
    msgqnum_t msg_qnum;
    msglen_t msg_qbytes;
    pid_t msg_lspid, msg_lrpid;
    unsigned long long __msg_cbytes;
    unsigned int __reserved[2];
};
#ifdef __cplusplus
extern "C" {
#endif
int msgget(key_t, int);
int msgctl(int, int, struct msqid_ds *);
int msgsnd(int, const void *, size_t, int);
ssize_t msgrcv(int, void *, size_t, long, int);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
static_assert(sizeof(struct ipc_perm) == 32, "wasm32 IPC permission ABI");
static_assert(sizeof(struct msqid_ds) == 88, "wasm32 message status ABI");
static_assert(offsetof(struct msqid_ds, msg_qnum) == 56, "wasm32 message count offset");
#else
_Static_assert(sizeof(struct ipc_perm) == 32, "wasm32 IPC permission ABI");
_Static_assert(sizeof(struct msqid_ds) == 88, "wasm32 message status ABI");
_Static_assert(offsetof(struct msqid_ds, msg_qnum) == 56, "wasm32 message count offset");
#endif
#endif
