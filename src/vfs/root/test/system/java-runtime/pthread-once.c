/* Expected observations belong to pthread-once-runtime.wast. */
#include "pthread-once.h"
#include <dlfcn.h>
#include <sys/wait.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pwd.h>
#include <locale.h>
extern int waste_kernel_mutation_enter_v1(void) __attribute__((import_module("waste_kernel"), import_name("mutation_enter_v1")));
extern int waste_kernel_mutation_leave_v1(void) __attribute__((import_module("waste_kernel"), import_name("mutation_leave_v1")));
extern int begin_once(void) __attribute__((import_module("waste_kernel"), import_name("once_begin_v1")));
extern int end_once(void) __attribute__((import_module("waste_kernel"), import_name("once_end_v1")));
/* Private ownership probe for the paired cleanup/initializer lease used by
 * pthread_once. Unlike an active callback, the extra function is never called. */
extern void __waste_cleanup_push_callback(__waste_cleanup_frame *, void (*)(void *), void *, uint32_t);
static uint32_t output[160];
static unsigned used;
static once_probe normal, retry, draining, fresh;
static pthread_once_t nested = PTHREAD_ONCE_INIT;
static unsigned nested_calls, nested_status, fork_error, fork_result, abort_canary;
static int atfork_registration[2], failed_fork_order, parent_fork_order;
static int child_registration_status = -1;
static int child_private_stream_lock_retained;
static int fork_random_expected;
static pthread_cond_t fork_condition = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t fork_condition_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t application_mutex = PTHREAD_MUTEX_INITIALIZER;
static sem_t fork_condition_ready;
static int fork_condition_child_repaired = -1;
static sem_t fork_semaphore, fork_semaphore_ready;
static void emit(unsigned value) { output[used++] = value; }
static void publish(once_probe *probe) {
    probe->first = 17; usleep(1000); probe->second = 34; usleep(1000); probe->third = 51;
}
static void normal_init(void) {
    normal.calls++;
    if (sem_wait(&normal.release)) _exit(90);
    publish(&normal);
}
static void nested_init(void) { nested_calls++; }
static void fresh_init(void) { fresh.calls++; publish(&fresh); }
static void draining_init(void) {
    draining.calls++;
    if (sem_wait(&draining.release)) _exit(91);
    /* The caller already owns an admission; nested initialization must remain
     * possible while a peer's fork closes admission to unrelated threads. */
    nested_status = pthread_once(&nested, nested_init);
    publish(&draining);
}
static void canary_cleanup(void *pointer) { abort_canary += *(unsigned *)pointer == 0x12345678u; }
static void retry_init(void) {
    retry.calls++;
    if (__atomic_fetch_add(&retry.attempts, 1, __ATOMIC_RELAXED) == 0) {
        unsigned canary = 0x12345678u;
        pthread_cleanup_push(canary_cleanup, &canary);
        if (sem_wait(&retry.release)) _exit(92);
        pthread_exit((void *)77);
        pthread_cleanup_pop(0);
    }
    publish(&retry);
}
static void self_fork_init(void) {
    errno = 0;
    fork_result = (unsigned)fork(); fork_error = errno;
}
static void prepare(once_probe *probe, void (*initialize)(void)) {
    probe->initialize = initialize;
    emit(sem_init(&probe->ready, 0, 0)); emit(sem_init(&probe->release, 0, 0));
}
static void dispose(once_probe *probe) {
    emit(sem_destroy(&probe->ready)); emit(sem_destroy(&probe->release));
}
static void contention(once_probe *probe, void *(*foreign)(void *), int exits) {
    pthread_t tids[4] = {0}; once_argument args[4];
    args[0] = (once_argument){probe, 0};
    emit(pthread_create(&tids[0], NULL, once_worker, &args[0]));
    emit(sem_wait(&probe->ready));
    /* The initializer's semaphore registers a real blocking wait. */
    while (!(__atomic_load_n(&probe->release._state, __ATOMIC_ACQUIRE) >> 32)) usleep(1000);
    for (unsigned i=1;i<4;i++) {
        args[i]=(once_argument){probe,i};
        emit(pthread_create(&tids[i], NULL, i&1 ? foreign : once_worker, &args[i]));
    }
    for (unsigned i=1;i<4;i++) emit(sem_wait(&probe->ready));
    emit(probe->calls); emit(sem_post(&probe->release));
    for (unsigned i=0;i<4;i++) {
        void *result = NULL;
        emit(pthread_join(tids[i], &result));
        emit((uintptr_t)result == (unsigned)(exits && !i ? 77 : 1));
        if (!(exits && !i)) { emit(probe->returns[i]); emit(probe->errors[i] == 80+i); }
    }
    emit(probe->calls); emit(probe->first == 17 && probe->second == 34 && probe->third == 51);
}
static int report_pipe[2];
static sem_t stream_lock_ready, stream_lock_release;
static void *stream_lock_worker(void *unused) {
    (void)unused;
    flockfile(stdout);
    if (sem_post(&stream_lock_ready) || sem_wait(&stream_lock_release)) return (void *)1;
    funlockfile(stdout);
    return NULL;
}
static char atfork_trace[8];
static unsigned atfork_used;
static void trace(char value) { atfork_trace[atfork_used++] = value; }
static void prepare_a(void) { trace('a'); }
static void prepare_b(void) { trace('b'); }
static void parent_a(void) { trace('A'); }
static void parent_b(void) { trace('B'); }
static void child_a(void) {
    child_registration_status = pthread_atfork(NULL, NULL, NULL);
    trace('C');
}
static void child_b(void) { trace('D'); }
static void private_stream_prepare(void) { flockfile(stdout); }
static void private_stream_parent(void) { funlockfile(stdout); }
static void private_stream_child(void) {
    funlockfile(stdout);
    child_private_stream_lock_retained = ftrylockfile(stdout) == 0;
    if (child_private_stream_lock_retained) funlockfile(stdout);
}
static int trace_is(const char *expected, unsigned length) {
    if (atfork_used != length) return 0;
    for (unsigned i = 0; i < length; i++) if (atfork_trace[i] != expected[i]) return 0;
    return 1;
}
static int fork_child_private_state_usable(void) {
    const char *value = getenv("WASTE_ATFORK_STATE");
    struct passwd *account = getpwuid(0);
    unsigned char *memory = malloc(32);
    int ok = value && !strcmp(value, "copied") && account &&
        !strcmp(account->pw_name, "root") && setlocale(LC_ALL, "C") != NULL &&
        memory != NULL && rand() == fork_random_expected;
    if (memory) {
        memory[0] = 0x5a;
        ok = ok && memory[0] == 0x5a;
        free(memory);
    }
    return ok;
}
static void *fork_worker(void *pointer) {
    (void)pointer;
    pid_t child = fork();
    if (!child) {
        int stream_repaired = ftrylockfile(stdout) == 0;
        if (stream_repaired) funlockfile(stdout);
        /* A copied once control must describe a completed initialization.
         * New initialization also repairs vanished peers' cleanup leases. */
        uint32_t report[] = {stream_repaired && trace_is("baCD", 4) && draining.first == 17 && draining.second == 34 && draining.third == 51 && child_registration_status == 0,
            nested_calls == 1, pthread_once(&fresh.control, fresh_init), fresh.calls == 1,
            pthread_cond_destroy(&fork_condition) == 0,
            fork_child_private_state_usable()};
        _exit(write(report_pipe[1], report, sizeof(report)) == sizeof(report) ? 0 : 93);
    }
    if (child < 0) return (void *)94;
    int status = -1;
    return (void *)(uintptr_t)(waitpid(child, &status, 0) == child && status == 0);
}
static void *fork_condition_worker(void *pointer) {
    (void)pointer;
    if (pthread_mutex_lock(&fork_condition_mutex) || sem_post(&fork_condition_ready))
        return (void *)1;
    int status = pthread_cond_wait(&fork_condition, &fork_condition_mutex);
    if (pthread_mutex_unlock(&fork_condition_mutex)) return (void *)2;
    return (void *)(uintptr_t)(status == 0);
}
static void *fork_semaphore_worker(void *pointer) {
    (void)pointer;
    if (sem_post(&fork_semaphore_ready) || sem_wait(&fork_semaphore))
        return (void *)1;
    return NULL;
}
static int admission_closed(void) {
    if (waste_kernel_mutation_enter_v1()) _exit(95);
    int result = begin_once();
    if (!result && end_once()) _exit(96);
    if (waste_kernel_mutation_leave_v1()) _exit(97);
    if (result && result != -EAGAIN) _exit(98);
    return result == -EAGAIN;
}
static void empty_cleanup(void *argument) { (void)argument; }
static void *lease_worker(void *argument) {
    __waste_cleanup_frame frame={0};
    __waste_cleanup_push_callback(&frame, empty_cleanup, NULL, (uint32_t)(uintptr_t)argument);
    if (sem_post(&normal.ready) || sem_wait(&normal.release)) _exit(100);
    __waste_cleanup_pop(&frame,0);
    return (void *)1;
}
static pthread_once_t recursive = PTHREAD_ONCE_INIT;
static void recursive_init(void) {
    if (write(1,"ONCE",4)!=4) _exit(102);
    pthread_once(&recursive,recursive_init);
    _exit(103);
}
int main(int argc, char **argv) {
    if (argc>1 && !strcmp(argv[1],"recursive")) {
        pthread_once(&recursive,recursive_init);
        return 104;
    }
    srand(0x5eed);
    fork_random_expected = rand();
    srand(0x5eed);
    if (setenv("WASTE_ATFORK_STATE", "copied", 1)) return 105;
    emit(sizeof(pthread_once_t)); emit(_Alignof(pthread_once_t)); emit(PTHREAD_ONCE_INIT);
    pthread_once_t invalid = 7;
    static pthread_once_t self = PTHREAD_ONCE_INIT;
    emit(pthread_once(NULL, nested_init)); emit(pthread_once(&invalid, NULL));
    emit(pthread_once(&invalid, nested_init)); emit(invalid);
    void *library = dlopen("/tmp/java-once.so.wasm", RTLD_NOW);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_once_worker") : NULL;
    emit(library != NULL); emit(foreign != NULL);
    if (!foreign) return 2;
    prepare(&normal, normal_init); contention(&normal, foreign, 0);
    errno = 123; emit(pthread_once(&normal.control, normal_init)); emit(errno); emit(normal.calls);
    dispose(&normal);
    prepare(&retry, retry_init); contention(&retry, foreign, 1); emit(abort_canary); dispose(&retry);
    atfork_registration[0] = pthread_atfork(prepare_a, parent_a, child_a);
    atfork_registration[1] = pthread_atfork(prepare_b, parent_b, child_b);
    emit(pthread_once(&self, self_fork_init)); emit(fork_result == (unsigned)-1); emit(fork_error);
    failed_fork_order = trace_is("baAB", 4); atfork_used = 0;
    prepare(&draining, draining_init); prepare(&fresh, fresh_init);
    pthread_t initializer=0, forker=0, newcomer=0; once_argument first={&draining,0}, next={&fresh,0};
    emit(pipe(report_pipe));
    pthread_t stream_holder = 0;
    if (sem_init(&stream_lock_ready, 0, 0) || sem_init(&stream_lock_release, 0, 0) ||
        pthread_create(&stream_holder, NULL, stream_lock_worker, NULL) ||
        sem_wait(&stream_lock_ready)) return 110;
    if (sem_init(&fork_condition_ready, 0, 0)) return 112;
    pthread_t condition_thread = 0;
    if (pthread_create(&condition_thread, NULL, fork_condition_worker, NULL) ||
        sem_wait(&fork_condition_ready)) return 113;
    while (!__atomic_load_n(&fork_condition._active, __ATOMIC_ACQUIRE)) usleep(1000);
    emit(pthread_create(&initializer,NULL,once_worker,&first)); emit(sem_wait(&draining.ready));
    while (!(__atomic_load_n(&draining.release._state,__ATOMIC_ACQUIRE)>>32)) usleep(1000);
    emit(pthread_create(&forker,NULL,fork_worker,NULL));
    while (!admission_closed()) usleep(1000);
    emit(pthread_create(&newcomer,NULL,once_worker,&next)); emit(sem_wait(&fresh.ready));
    emit(fresh.calls); emit(sem_post(&draining.release));
    void *result=NULL;
    emit(pthread_join(initializer,&result)); emit((uintptr_t)result); emit(nested_status); emit(nested_calls);
    emit(pthread_join(forker,&result)); emit((uintptr_t)result);
    parent_fork_order = trace_is("baAB", 4);
    if (pthread_mutex_lock(&fork_condition_mutex) || pthread_cond_signal(&fork_condition) ||
        pthread_mutex_unlock(&fork_condition_mutex) || pthread_join(condition_thread, &result) ||
        sem_destroy(&fork_condition_ready)) return 114;
    if (result != (void *)1) return 115;
    if (sem_post(&stream_lock_release) || pthread_join(stream_holder, &result) || result ||
        sem_destroy(&stream_lock_ready) || sem_destroy(&stream_lock_release)) return 111;
    emit(pthread_join(newcomer,&result)); emit((uintptr_t)result); emit(fresh.calls);
    uint32_t report[6]={99,99,99,99,99,99}; emit(read(report_pipe[0],report,sizeof(report))==sizeof(report));
    for(unsigned i=0;i<4;i++) emit(report[i]);
    fork_condition_child_repaired = report[4];
    emit(close(report_pipe[0])); emit(close(report_pipe[1])); dispose(&draining); dispose(&fresh);
    /* Force the otherwise short interval after a once attempt has installed
     * its cleanup record but before its initializer is called or discarded. */
    prepare(&normal, normal_init);
    void (*foreign_init)(void) = (void (*)(void))dlsym(library,"java_once_initialize");
    emit(foreign_init != NULL);
    emit(pthread_create(&initializer,NULL,lease_worker,(void *)foreign_init));
    emit(sem_wait(&normal.ready));
    while (!(__atomic_load_n(&normal.release._state,__ATOMIC_ACQUIRE)>>32)) usleep(1000);
    emit(dlclose(library) == -1);
    pid_t child = fork();
    if (!child) _exit(dlclose(library) == 0 ? 0 : 101);
    int status=-1;
    emit(child>0 && waitpid(child,&status,0)==child && status==0);
    emit(dlclose(library) == -1);
    emit(sem_post(&normal.release)); emit(pthread_join(initializer,&result)); emit((uintptr_t)result);
    dispose(&normal);
    emit(dlclose(library));
    emit(atfork_registration[0]); emit(atfork_registration[1]);
    emit(failed_fork_order); emit(parent_fork_order);
    emit(fork_condition_child_repaired);
    emit(report[5]);
    if (pthread_mutex_lock(&application_mutex)) return 117;
    if (pthread_atfork(private_stream_prepare, private_stream_parent,
                      private_stream_child)) return 119;
    atfork_used = 0;
    child = fork();
    if (!child) {
        int retained = pthread_mutex_trylock(&application_mutex) == EBUSY &&
            pthread_mutex_unlock(&application_mutex) == 0 &&
            child_private_stream_lock_retained;
        _exit(retained ? 0 : 118);
    }
    status = -1;
    emit(child > 0 && waitpid(child, &status, 0) == child && status == 0);
    emit(pthread_mutex_unlock(&application_mutex) == 0);
    emit(rand() == fork_random_expected);
    pthread_t semaphore_waiter = 0;
    if (sem_init(&fork_semaphore, 0, 0) ||
        sem_init(&fork_semaphore_ready, 0, 0) ||
        pthread_create(&semaphore_waiter, NULL, fork_semaphore_worker, NULL) ||
        sem_wait(&fork_semaphore_ready)) return 122;
    while (!(__atomic_load_n(&fork_semaphore._state, __ATOMIC_ACQUIRE) >> 32))
        usleep(1000);
    child = fork();
    if (!child) {
        int value = -1;
        int usable = sem_getvalue(&fork_semaphore, &value) == 0 && value == 0 &&
                     sem_destroy(&fork_semaphore) == 0;
        _exit(usable ? 0 : 123);
    }
    status = -1;
    int semaphore_child_ok = child > 0 && waitpid(child, &status, 0) == child &&
                             status == 0;
    int semaphore_parent_ok = sem_post(&fork_semaphore) == 0 &&
                              pthread_join(semaphore_waiter, &result) == 0 && !result &&
                              sem_destroy(&fork_semaphore) == 0 &&
                              sem_destroy(&fork_semaphore_ready) == 0;
    emit(semaphore_child_ok && semaphore_parent_ok);
    return write(1,output,used*sizeof(*output))==(ssize_t)(used*sizeof(*output)) ? 0 : 3;
}
