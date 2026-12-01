/* Force dependency loading before main TLS initialization. No dynamic TLS
 * shortcut: the DSO checks a nonzero linker template before constructing. */
#include "tls-dtor.h"
#include <stdlib.h>
#include <string.h>
extern "C" void java_tls_dtor_touch(tls_payload *)
    __attribute__((import_module("java-tls-dtor"), import_name("java_tls_dtor_touch")));
static pthread_key_t key;
static pthread_t initial_tid;
static tls_stats stats;
static tls_payload data = {&stats,&key,0,0,0,71,0,-1,-1,0};
static unsigned root_seen;
static thread_local unsigned root_marker=29;
struct root_tracked {
    ~root_tracked() {
        root_seen=stats.sequence+1000+(root_marker==37 ? 0 : 10000);
        usleep(1000);
    }
};
static void root_touch(void) {
    if (root_marker!=29) __builtin_trap();
    root_marker=37;
    thread_local root_tracked value;
    (void)&value;
}
static void key_destructor(void *argument) {
    tls_payload *payload=(tls_payload *)argument;
    payload->stats->sequence=payload->stats->sequence*10+9;
    payload->stats->key_calls++;
}
static void process_report(void) {
    uint32_t report[]={stats.sequence,stats.calls,stats.errno_ok,stats.tls_ok,
        stats.self_ok,stats.key_calls,stats.child_ok,root_seen};
    if (write(1,report,sizeof(report)) != sizeof(report)) _exit(101);
}
static void *join_initial(void *argument) {
    (void)argument;
    void *result=0;
    int joined=pthread_join(initial_tid,&result);
    uint32_t report[]={(uint32_t)joined,(uint32_t)(uintptr_t)result,stats.sequence,
        stats.calls,stats.errno_ok,stats.tls_ok,stats.self_ok,stats.key_calls,stats.child_ok,root_seen};
    if (write(1,report,sizeof(report)) != sizeof(report)) _exit(102);
    return 0;
}
static void *exit_worker(void *argument) {
    root_touch();
    java_tls_dtor_touch((tls_payload *)argument);
    exit(0);
}
extern "C" int main(int argc, char **argv) {
    if (argc != 2) return 90;
    if (!strcmp(argv[1],"initial")) {
        pthread_t peer;
        initial_tid=pthread_self();
        if (pthread_key_create(&key,key_destructor) || pthread_setspecific(key,&data)) return 91;
        root_touch();
        java_tls_dtor_touch(&data);
        if (pthread_create(&peer,0,join_initial,0)) return 92;
        pthread_exit((void *)0x1234);
    }
    if (!strcmp(argv[1],"worker-exit")) {
        pthread_t peer;
        if (atexit(process_report) || pthread_create(&peer,0,exit_worker,&data)) return 93;
        pthread_join(peer,0); return 94;
    }
    root_touch();
    java_tls_dtor_touch(&data);
    if (atexit(process_report)) return 95;
    if (!strcmp(argv[1],"trap")) { uint32_t value=789; write(1,&value,4); __builtin_trap(); }
    if (!strcmp(argv[1],"immediate")) { uint32_t value=456; write(1,&value,4); _Exit(0); }
    if (!strcmp(argv[1],"exec")) {
        char *args[]={(char *)"/tmp/java-tls-dtor.wasm",(char *)"after-exec",0};
        execv(args[0],args); return 96;
    }
    if (!strcmp(argv[1],"exit")) exit(0);
    return 0;
}
