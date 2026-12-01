#ifndef WASTE_SYS_SIGEVENT_H
#define WASTE_SYS_SIGEVENT_H
#include <sys/types.h>

union sigval { int sival_int; void *sival_ptr; };
struct sigevent {
    union sigval sigev_value;
    int sigev_signo, sigev_notify;
    void (*sigev_notify_function)(union sigval);
    pthread_attr_t *sigev_notify_attributes;
    unsigned int __reserved[3];
};
#define SIGEV_SIGNAL 0
#define SIGEV_NONE 1
#define SIGEV_THREAD 2
#endif
