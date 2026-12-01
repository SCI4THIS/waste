#include "pthread-cleanup.h"
#include <errno.h>
#include <sys/wait.h>
#include <stdlib.h>
static volatile unsigned java_atfork_state;
extern "C" void java_atfork_prepare(void) { java_atfork_state=java_atfork_state*10+1; }
extern "C" void java_atfork_parent(void) { java_atfork_state=java_atfork_state*10+2; }
extern "C" void java_atfork_child(void) { java_atfork_state=java_atfork_state*10+3; }
static thread_local unsigned marker=53;
struct tls_object {
    cleanup_payload *data;
    explicit tls_object(cleanup_payload *p):data(p) {}
    ~tls_object() {
        if (data->mode>=6 && data->mode<=8) { uint32_t poison=0xdeadbeef; write(1,&poison,4); }
        data->stats->sequence=data->stats->sequence*10+4;
        data->stats->tls_dtors++;
        usleep(1000);
    }
};
extern "C" void java_cleanup_handler(void *pointer) {
    cleanup_argument *argument=(cleanup_argument *)pointer;
    cleanup_payload *data=argument->data;
    cleanup_stats *stats=data->stats;
    unsigned tag=argument->tag;
    if (data->mode>=5 && data->mode<=8) { uint32_t poison=0xdeadbeef; write(1,&poison,4); }
    unsigned intact=cleanup_argument_valid(argument);
    stats->sequence=stats->sequence*10+tag;
    stats->calls++;
    stats->errno_ok += errno==91;
    stats->tls_ok += marker==71;
    if (tag==2) {
        if (data->mode==2) { cleanup_notify(&data->ready); cleanup_await(&data->go); }
        if (data->mode==3) {
            int child=fork();
            if (!child) data->child=1;
            else {
                int status=-1;
                unsigned report[4]={0};
                stats->transition_ok=child>0 && waitpid(child,&status,0)==child && !status &&
                    read(data->read_fd,report,sizeof(report))==sizeof(report) &&
                    report[0]==23149 && report[1]==3 && report[2]==3 && report[3]==1;
            }
        }
        cleanup_argument nested;
        cleanup_argument_init(&nested,3,data);
        pthread_cleanup_push(java_cleanup_handler,&nested);
        pthread_cleanup_pop(1);
        if (data->mode==4) pthread_exit((void *)0x5678);
    }
    usleep(1000);
    stats->stack_ok += intact && cleanup_argument_valid(argument);
}
static void (*routine(cleanup_payload *data))(void *) {
    data->stats->evaluations++;
    return java_cleanup_handler;
}
static void *argument(cleanup_argument *value) { value->data->stats->evaluations++; return value; }
extern "C" void *java_cleanup_start(void *pointer) {
    cleanup_payload *data=(cleanup_payload *)pointer;
    if (marker!=53) __builtin_trap();
    marker=71;
    thread_local tls_object object(data);
    if (pthread_setspecific(*data->key,data)) return (void *)999;
    cleanup_argument first,second;
    cleanup_argument_init(&first,1,data); cleanup_argument_init(&second,2,data);
    errno=91;
    pthread_cleanup_push(routine(data),argument(&first));
    pthread_cleanup_push(routine(data),argument(&second));
    if (data->mode==8 || data->mode==9) {
        char *args[]={(char *)(data->mode==8 ? "/tmp/java-cleanup.wasm" : "/tmp/missing-cleanup.wasm"),(char *)"after-exec",0};
        int status=execv(args[0],args);
        data->stats->transition_ok=status==-1 && errno==ENOENT;
        errno=91;
    }
    if (data->mode==5) exit(0);
    if (data->mode==6 || data->mode==7) {
        uint32_t value=data->mode==6 ? 888 : 889;
        write(1,&value,4);
        if (data->mode==6) _Exit(0);
        __builtin_trap();
    }
    if (data->mode && data->mode!=4) pthread_exit((void *)0x1234);
    pthread_cleanup_pop(++data->stats->evaluations);
    pthread_cleanup_pop((++data->stats->evaluations,0));
    return (void *)0x1234;
}
