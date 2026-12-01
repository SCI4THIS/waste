#include "tls-dtor.h"
#include <errno.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <string.h>
static thread_local unsigned marker = 53;
static void touch_third(tls_payload *);
struct tracked {
    unsigned id;
    tls_payload *data;
    tracked(unsigned value, tls_payload *payload): id(value), data(payload) {}
    ~tracked() {
        tls_stats *stats = data->stats;
        stats->sequence = stats->sequence * 10 + id;
        stats->calls++;
        stats->errno_ok += errno == 91;
        stats->tls_ok += marker == data->marker;
        stats->self_ok += pthread_equal(pthread_self(), data->tid);
        if (id == 2) {
            touch_third(data);
            if (data->mode == 2) { tls_notify(data->ready); tls_await(data->go); }
            if (data->mode == 4) {
                int child = fork();
                if (!child) data->child = 1;
                else {
                    int status = -1;
                    unsigned report[6] = {0};
                    stats->child_ok = child > 0 && waitpid(child, &status, 0) == child && !status &&
                        read(data->read_report, report, sizeof(report)) == sizeof(report) &&
                        report[0] == 2319 && report[1] == 3 && report[2] == 3 &&
                        report[3] == 3 && report[4] == 3 && report[5] == 1;
                }
            }
        }
        usleep(1000);
    }
};
static void touch_first(tls_payload *data) { thread_local tracked first(1, data); (void)first.id; }
static void touch_second(tls_payload *data) { thread_local tracked second(2, data); (void)second.id; }
static void touch_third(tls_payload *data) { thread_local tracked third(3, data); (void)third.id; }
extern "C" void java_tls_dtor_touch(tls_payload *data) {
    if (marker != 53) __builtin_trap();
    data->tid = pthread_self();
    marker = data->marker;
    touch_first(data); touch_second(data); touch_first(data);
    errno = 91;
}
extern "C" void *java_tls_dtor_start(void *argument) {
    tls_payload *data = (tls_payload *)argument;
    java_tls_dtor_touch(data);
    if (pthread_setspecific(*data->key, data)) return (void *)999;
    if (data->mode == 1) pthread_exit((void *)0x1234);
    return (void *)0x1234;
}
/* A root-defined destructor can retain this home DSO independently of code. */
static unsigned storage = 73;
extern "C" unsigned *java_tls_dtor_storage(void) { return &storage; }

extern "C" unsigned char __dso_handle;
extern "C" void *java_tls_dtor_home(void) { return &__dso_handle; }

extern "C" void __wasm_call_dtors(void) {
    const char *mode=getenv("WASTE_TLS_TEARDOWN_MODE");
    if (mode && !strcmp(mode,"teardown-trap")) __builtin_trap();
    if (mode && !strcmp(mode,"teardown-yield")) usleep(1000);
}
