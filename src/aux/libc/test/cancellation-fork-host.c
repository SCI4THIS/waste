/* Optional native-libc reference: disabled + pending cancellation survives fork.
 * Build with cc -pthread -Wall -Wextra -Werror; stdout is four native ints:
 * original enabled (0), child disabled (1), cancellation cleanup ran (1),
 * child wait status (0). The forking parent is single-threaded. */
#include <pthread.h>
#include <unistd.h>
#include <sys/wait.h>
#include <stdint.h>
static void cancelled(void *argument) {
    int value = 1;
    int fd = *(int *)argument;
    if (write(fd, &value, sizeof(value)) != sizeof(value)) _exit(8);
    _exit(0);
}
int main(void) {
    int fd[2], old = -1, output[4];
    if (pipe(fd) || pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) || pthread_cancel(pthread_self())) return 2;
    output[0] = old;
    int child = fork();
    if (child < 0) return 3;
    if (!child) {
        close(fd[0]);
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old)) _exit(4);
        if (write(fd[1], &old, sizeof(old)) != sizeof(old)) _exit(5);
        pthread_cleanup_push(cancelled, &fd[1]);
        if (pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, 0)) _exit(6);
        pthread_testcancel();
        pthread_cleanup_pop(0);
        old = 0;
        if (write(fd[1], &old, sizeof(old)) != sizeof(old)) _exit(7);
        _exit(0);
    }
    close(fd[1]);
    unsigned char *to = (unsigned char *)&output[1];
    unsigned remaining = 2 * sizeof(int);
    while (remaining) {
        int count = read(fd[0], to, remaining);
        if (count <= 0) return 9;
        remaining -= (unsigned)count;
        to += count;
    }
    if (waitpid(child, &output[3], 0) != child) return 10;
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 11;
}
