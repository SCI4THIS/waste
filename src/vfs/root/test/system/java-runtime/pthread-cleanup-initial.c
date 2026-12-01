#include "pthread-cleanup.h"
#include <stdlib.h>
#include <string.h>
extern void *java_cleanup_start(void *)
    __attribute__((import_module("java-cleanup"),import_name("java_cleanup_start")));
static pthread_key_t key;
static pthread_t initial;
static cleanup_stats stats;
static cleanup_payload data={&stats,&key,0,0,0,0,1,0,-1,-1};
static void key_destructor(void *unused) {
    (void)unused;
    stats.sequence=stats.sequence*10+9;
    stats.key_calls++;
    stats.key_cleared += pthread_getspecific(key)==0;
}
static void *joiner(void *unused) {
    (void)unused;
    void *result=0;
    int joined=pthread_join(initial,&result);
    uint32_t report[]={(uint32_t)joined,(uint32_t)(uintptr_t)result,stats.sequence,
        stats.calls,stats.stack_ok,stats.errno_ok,stats.tls_ok,stats.tls_dtors,stats.key_calls,
        stats.key_cleared,stats.transition_ok,stats.evaluations};
    if (write(1,report,sizeof(report))!=sizeof(report)) _exit(101);
    return 0;
}
static void process_report(void) {
    uint32_t report[]={stats.sequence,stats.calls,stats.stack_ok,stats.errno_ok,stats.tls_ok,
        stats.tls_dtors,stats.key_calls,stats.key_cleared,stats.transition_ok,stats.evaluations};
    if (write(1,report,sizeof(report))!=sizeof(report)) _exit(102);
}
int main(int argc,char **argv) {
    initial=pthread_self();
    if (pthread_key_create(&key,key_destructor)) return 90;
    if (argc>1 && strcmp(argv[1],"exec-fail")) {
        data.mode=!strcmp(argv[1],"process-exit") ? 5 : !strcmp(argv[1],"immediate") ? 6 : !strcmp(argv[1],"exec") ? 8 : 7;
        if (atexit(process_report)) return 92;
        java_cleanup_start(&data);
        return 93;
    }
    if (argc>1) data.mode=9;
    pthread_t thread;
    if (pthread_create(&thread,0,joiner,0)) return 91;
    java_cleanup_start(&data);
    return 92;
}
