#include <errno.h>
#include <poll.h>
#include <sys/uio.h>
#include <unistd.h>
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
extern long waste_uio_env_read(int, void *, size_t)
  __attribute__((import_module("env"), import_name("read")));
extern long waste_uio_env_write(int, const void *, size_t)
  __attribute__((import_module("env"), import_name("write")));
#endif

static ssize_t transfer_vectors(int fd, const struct iovec *vectors, int count,
                                int writing) {
  if (count < 0 || count > IOV_MAX || (count && !vectors)) {
    errno = EINVAL;
    return -1;
  }
#ifdef WASTE_SHARED_MEMORY_V1
  if (!count) pthread_testcancel();
#endif
  ssize_t total = 0;
  for (int i = 0; i < count; ++i) {
    if (vectors[i].iov_len > (size_t)SSIZE_MAX - (size_t)total) {
      if (total) return total;
      errno = EINVAL;
      return -1;
    }
    ssize_t result;
#ifdef WASTE_SHARED_MEMORY_V1
    if (total > 0 && vectors[i].iov_len) {
      struct pollfd check = {.fd = fd, .events = writing ? POLLOUT : POLLIN};
      int ready = poll(&check, 1, 0);
      if (ready <= 0 || !(check.revents & (writing ? POLLOUT : POLLIN))) break;
      long raw = writing ? waste_uio_env_write(fd, vectors[i].iov_base, vectors[i].iov_len)
                         : waste_uio_env_read(fd, vectors[i].iov_base, vectors[i].iov_len);
      if (raw < -1) { errno = (int)-raw; result = -1; }
      else result = (ssize_t)raw;
    } else
#endif
      result = writing ? write(fd, vectors[i].iov_base, vectors[i].iov_len)
                       : read(fd, vectors[i].iov_base, vectors[i].iov_len);
    if (result < 0) return total ? total : -1;
    total += result;
    if ((size_t)result != vectors[i].iov_len) break;
  }
  return total;
}

ssize_t readv(int fd, const struct iovec *vectors, int count) {
  return transfer_vectors(fd, vectors, count, 0);
}

ssize_t writev(int fd, const struct iovec *vectors, int count) {
  return transfer_vectors(fd, vectors, count, 1);
}
