#include <errno.h>
#include <poll.h>
#include <sys/select.h>
#include "../include/cancellation.h"

int poll(struct pollfd *fds, nfds_t count, int timeout_ms) {
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_testcancel();
#endif
  if (count && !fds) { errno = EFAULT; return -1; }
  if (timeout_ms < -1) { errno = EINVAL; return -1; }

  fd_set reads, writes;
  FD_ZERO(&reads);
  FD_ZERO(&writes);
  int max_fd = -1;
  int invalid = 0;
  for (nfds_t i = 0; i < count; i++) {
    fds[i].revents = 0;
    if (fds[i].fd < 0) continue;
    if (fds[i].fd >= FD_SETSIZE) {
      fds[i].revents = POLLNVAL;
      invalid++;
      continue;
    }
    if (fds[i].events & (POLLIN | POLLPRI)) FD_SET(fds[i].fd, &reads);
    if (fds[i].events & POLLOUT) FD_SET(fds[i].fd, &writes);
    if (fds[i].fd > max_fd) max_fd = fds[i].fd;
  }
  if (invalid) return invalid;

  struct timeval interval, *wait = 0;
  if (timeout_ms >= 0) {
    interval.tv_sec = timeout_ms / 1000;
    interval.tv_usec = (timeout_ms % 1000) * 1000;
    wait = &interval;
  }
  WASTE_CANCEL_POINT_BEGIN();
  int result = select(max_fd + 1, max_fd >= 0 ? &reads : 0,
                      max_fd >= 0 ? &writes : 0, 0, wait);
  WASTE_CANCEL_POINT_END();
  if (result < 0) return -1;

  int ready = 0;
  for (nfds_t i = 0; i < count; i++) {
    int fd = fds[i].fd;
    if (fd < 0 || fd >= FD_SETSIZE) continue;
    if ((fds[i].events & (POLLIN | POLLPRI)) && FD_ISSET(fd, &reads))
      fds[i].revents |= POLLIN;
    if ((fds[i].events & POLLOUT) && FD_ISSET(fd, &writes))
      fds[i].revents |= POLLOUT;
    if (fds[i].revents) ready++;
  }
  return ready;
}
