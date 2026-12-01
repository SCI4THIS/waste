#ifndef WASTE_ERRNO_H
#define WASTE_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif
int *__errno_location(void);
#ifdef __cplusplus
}
#endif
#define errno (*__errno_location())

#define EPERM 1
#define ENOENT 2
#define ENOEXEC 8
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define E2BIG 7
#define ENOMSG 42
#define EIDRM 43
#define EMSGSIZE 90
#define ECHILD 10
#define EBADF 9
#define EAGAIN 11
#define EINPROGRESS 115
#define EWOULDBLOCK EAGAIN
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EEXIST 17
#define EBUSY 16
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ESPIPE 29
#define ENOTTY 25
#define ENODATA 61
#define ETXTBSY 26
#define EFBIG 27
#define ENOSPC 28
#define EPIPE 32
#define EDEADLK 35
#define ENOLCK 37
#define ENOTEMPTY 39
#define ENAMETOOLONG 36
#define ENODEV 19
#define ENXIO 6
#define ENFILE 23
#define EMFILE 24
#define EROFS 30
#define EXDEV 18
#define ENOSYS 38
#define EOPNOTSUPP 95
#define ENOTSUP EOPNOTSUPP
#define EOVERFLOW 75
#define ERANGE 34
#define ELOOP 40
#define ESTALE 116
#define EDOM 33
#define EILSEQ 84
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define ENETUNREACH 101
#define EADDRINUSE 98
#define ECONNABORTED 103
#define ECONNRESET 104
#define EHOSTUNREACH 113
#define ENOTCONN 107
#define ENOPROTOOPT 92
#define ECANCELED 125
#define EAFNOSUPPORT 97
#define EADDRNOTAVAIL 99
#define EINPROGRESS 115
#define EPROTONOSUPPORT 93

#endif
