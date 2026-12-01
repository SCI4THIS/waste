#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>

__attribute__((constructor)) static void loader_cancel_constructor(void) {
    const char ready_path[] = "/tmp/java-loader-cancel.ready";
    int descriptor = open(ready_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return;
    (void)write(descriptor, "1", 1);
    (void)close(descriptor);
    /* Keep the constructor suspended in a cancellation point. The controlling
     * thread requests cancellation after observing the ready file. */
    (void)pause();
    pthread_testcancel();
}
