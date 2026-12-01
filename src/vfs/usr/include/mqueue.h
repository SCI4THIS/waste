#ifndef WASTE_MQUEUE_H
#define WASTE_MQUEUE_H
#include <sys/types.h>
#include <time.h>
#include <fcntl.h>
#include <waste/abi/mqueue.h>
#include <waste/abi/availability.h>

typedef int mqd_t;
struct mq_attr {
    long mq_flags, mq_maxmsg, mq_msgsize, mq_curmsgs;
    long __reserved[4];
};
#ifdef __cplusplus
static_assert(sizeof(struct mq_attr) == WASTE_MQ_ATTR_BYTES, "wasm32 queue attribute ABI");
#else
_Static_assert(sizeof(struct mq_attr) == WASTE_MQ_ATTR_BYTES, "wasm32 queue attribute ABI");
#endif
struct sigevent;
#ifdef __cplusplus
extern "C" {
#endif
mqd_t mq_open(const char *, int, ...);
int mq_close(mqd_t);
int mq_unlink(const char *);
int mq_getattr(mqd_t, struct mq_attr *);
int mq_setattr(mqd_t, const struct mq_attr *, struct mq_attr *);
int mq_notify(mqd_t, const struct sigevent *) WASTE_UNAVAILABLE("POSIX queue asynchronous notification is not implemented");
int mq_send(mqd_t, const char *, size_t, unsigned);
ssize_t mq_receive(mqd_t, char *, size_t, unsigned *);
int mq_timedsend(mqd_t, const char *, size_t, unsigned, const struct timespec *);
ssize_t mq_timedreceive(mqd_t, char *, size_t, unsigned *, const struct timespec *);
#ifdef __cplusplus
}
#endif
#endif
