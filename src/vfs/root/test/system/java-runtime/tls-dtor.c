#include "tls-dtor.h"
#include <stdlib.h>
#include <errno.h>
#include <dlfcn.h>
#include <string.h>
#include <sys/wait.h>
extern int __cxa_thread_atexit(void (*)(void *), void *, void *);
extern int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
static uint32_t output[128], ready[2], go[2];
static unsigned count, noops, home_value;
static int exhaust_report[6], home_status;
static pthread_key_t key;
static tls_stats stats[2];
static tls_payload data[2];
static void *library;
static void *(*start)(void *);
static void record(int value) { output[count++] = (uint32_t)value; }
static void key_destructor(void *argument) {
    tls_payload *p = argument;
    tls_stats *s = p->stats;
    s->sequence = s->sequence * 10 + 9;
    __atomic_add_fetch(&s->key_calls,1,__ATOMIC_RELEASE);
    if (p->child) {
        uint32_t report[] = {s->sequence,s->calls,s->errno_ok,s->tls_ok,s->self_ok,s->key_calls};
        if (write(p->report, report, sizeof(report)) != sizeof(report)) _exit(101);
        close(p->report);
    }
}
static void report_stats(tls_stats *s) {
    record(s->sequence); record(s->calls); record(s->errno_ok); record(s->tls_ok);
    record(s->self_ok); record(s->key_calls); record(s->child_ok);
}
static void noop(void *argument) { (void)argument; noops++; }
static void *exhaust(void *argument) {
    (void)argument;
    errno = 87;
    exhaust_report[0]=__cxa_thread_atexit(0,0,0); exhaust_report[1]=errno;
    exhaust_report[2]=__cxa_thread_atexit(noop,0,(void *)UINT32_MAX); exhaust_report[3]=errno;
    unsigned admitted = 0;
    while (!__cxa_thread_atexit_impl(noop, 0, 0)) admitted++;
    exhaust_report[4]=admitted; exhaust_report[5]=errno;
    return (void *)123;
}
static void home_destructor(void *argument) { home_value = *(unsigned *)argument; usleep(1000); }
static void *home_worker(void *argument) {
    void **values = argument;
    home_status=__cxa_thread_atexit(home_destructor,values[0],values[1]);
    tls_notify(&ready[0]); tls_await(&go[0]);
    return 0;
}
static void reset(unsigned i, unsigned mode) {
    stats[i] = (tls_stats){0}; ready[i] = go[i] = 0;
    data[i] = (tls_payload){&stats[i],&key,&ready[i],&go[i],mode,71+i,0,-1,-1,0};
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "after-exec")) { uint32_t value = 987; return write(1,&value,4)==4 ? 0 : 99; }
    library = dlopen("/tmp/java-tls-dtor.so.wasm", RTLD_NOW);
    if (!library) return 90;
    start = (void *(*)(void *))dlsym(library,"java_tls_dtor_start");
    if (!start) return 91;
    if (argc > 1) {
        if (setenv("WASTE_TLS_TEARDOWN_MODE",argv[1],1)) return 92;
        uint32_t value=654; write(1,&value,4);
        int closed = dlclose(library);
        if (!strcmp(argv[1], "teardown-yield")) {
            value = closed ? 0xbad : 655;
            write(1, &value, 4);
            return closed ? 93 : 0;
        }
        value=0xbad; write(1,&value,4); return 93;
    }
    reset(0,0);
    pthread_t thread;
    void *result = 0;
    record(pthread_create(&thread,0,exhaust,0));
    record(pthread_join(thread,&result)); record((int)(uintptr_t)result); record(noops);
    for (unsigned i=0;i<6;i++) record(exhaust_report[i]);
    record(pthread_key_create(&key,key_destructor));
    for (unsigned mode=0; mode<2; mode++) {
        reset(0,mode);
        record(pthread_create(&thread,0,start,&data[0]));
        record(pthread_join(thread,&result)); record((int)(uintptr_t)result);
        report_stats(&stats[0]);
    }
    /* Two blocked destructor calls retain independent TLS and code. Fork
     * repair must remove both vanished peer interests in the child only. */
    pthread_t peers[2];
    for (unsigned i=0;i<2;i++) { reset(i,2); record(pthread_create(&peers[i],0,start,&data[i])); }
    tls_await(&ready[0]); tls_await(&ready[1]);
    record(dlclose(library));
    int descriptors[2]; if (pipe(descriptors)) return 98;
    int child=fork();
    if (!child) { int closed=dlclose(library); write(descriptors[1],&closed,4); _exit(0); }
    int status=-1, closed=-99;
    record(waitpid(child,&status,0)==child); record(status);
    record(read(descriptors[0],&closed,4)); record(closed);
    close(descriptors[0]); close(descriptors[1]);
    record(dlclose(library));
    for (unsigned i=0;i<2;i++) tls_notify(&go[i]);
    for (unsigned i=0;i<2;i++) { record(pthread_join(peers[i],&result)); report_stats(&stats[i]); }
    /* Fork within a running destructor preserves its active lease and list. */
    if (pipe(descriptors)) return 98;
    reset(0,4); data[0].report=descriptors[1]; data[0].read_report=descriptors[0];
    record(pthread_create(&thread,0,start,&data[0]));
    record(pthread_join(thread,&result)); report_stats(&stats[0]);
    close(descriptors[0]); close(descriptors[1]);
    /* A detached thread retains its TLS through destructor waits too. */
    reset(0,2);
    record(pthread_create(&thread,0,start,&data[0])); tls_await(&ready[0]);
    record(pthread_detach(thread)); record(dlclose(library)); tls_notify(&go[0]);
    while (!__atomic_load_n(&stats[0].key_calls,__ATOMIC_ACQUIRE)) usleep(1000);
    usleep(1000); report_stats(&stats[0]);
    /* Home DSO retention even when the destructor's code belongs to main. */
    unsigned *(*storage)(void)=(unsigned *(*)(void))dlsym(library,"java_tls_dtor_storage");
    void *(*get_home)(void)=(void *(*)(void))dlsym(library,"java_tls_dtor_home");
    void *home=get_home ? get_home() : 0;
    void *values[]={storage ? storage() : 0,home};
    if (!values[0] || !home) return 99;
    ready[0]=go[0]=0;
    record(pthread_create(&thread,0,home_worker,values)); tls_await(&ready[0]); record(home_status);
    record(dlclose(library)); tls_notify(&go[0]);
    record(pthread_join(thread,&result)); record(home_value);
    record(pthread_key_delete(key)); record(dlclose(library));
    return write(1,output,count*4)==(ssize_t)(count*4) ? 0 : 100;
}
