#include "pthread-key.h"
#include <errno.h>
#include <sys/wait.h>
static thread_local unsigned calls;

extern "C" void java_key_destructor(void *pointer) {
    key_payload *data = (key_payload *)pointer;
    key_stats *stats = data->stats;
    stats->calls++;
    stats->cleared += pthread_getspecific(*data->key) == 0;
    stats->tls_calls = ++calls;
    stats->error = errno;
    if (data->mode == 2) stats->deleted = pthread_key_delete(*data->key) == 0;
    if (data->mode == 3) { key_notify(data->ready); key_await(data->go); }
    if (data->mode == 4) {
        int child = fork();
        if (!child) {
            errno = 77;
            uint32_t report[] = {(uint32_t)pthread_key_delete(*data->key),
                pthread_getspecific(*data->key) == 0, (uint32_t)errno};
            if (write(data->report, report, sizeof(report)) != sizeof(report)) _exit(99);
            close(data->report);
        } else {
            int status = -1;
            stats->child_ok = child > 0 && waitpid(child, &status, 0) == child && status == 0;
        }
    }
    if (stats->calls < data->limit) stats->sets += pthread_setspecific(*data->key, pointer) == 0;
    usleep(1000);
}
