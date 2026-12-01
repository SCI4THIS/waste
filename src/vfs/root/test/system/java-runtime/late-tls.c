/* Compiled observer; late-tls.wast owns the result assertions. */
#ifdef WASTE_LATE_TLS_DSO
#include <fcntl.h>
#include <unistd.h>
alignas(64) static thread_local int value = 41;
static int constructors;
struct lifetime {
    lifetime() { constructors = value == 41 ? 1 : -100; }
};
static lifetime instance;
struct thread_lifetime {
    ~thread_lifetime() {
        int fd = open("/tmp/late-tls-events", O_WRONLY | O_APPEND);
        if (fd >= 0) { (void)write(fd, &value, sizeof(value)); (void)close(fd); }
    }
};
extern "C" {
__attribute__((visibility("default"))) int late_read(void) { return value; }
__attribute__((visibility("default"))) void late_write(int next) { value = next; }
__attribute__((visibility("default"))) int late_constructors(void) { return constructors; }
__attribute__((visibility("default"))) void late_touch(void) { static thread_local thread_lifetime object; }
}
#elif defined(WASTE_LATE_TLS_JNI)
#include <dlfcn.h>
#include <stdint.h>
__attribute__((visibility("default")))
int Java_JavaLateTlsProbe_open(void *env, void *klass) {
    (void)env; (void)klass;
    return (int)(uintptr_t)dlopen("/tmp/late-tls.so.wasm", RTLD_NOW);
}
__attribute__((visibility("default")))
int Java_JavaLateTlsProbe_close(void *env, void *klass, int handle) {
    (void)env; (void)klass;
    return dlclose((void *)(uintptr_t)handle);
}
__attribute__((visibility("default")))
int Java_JavaLateTlsProbe_read(void *env, void *klass, int handle) {
    (void)env; (void)klass;
    int (*function)(void) = (int (*)(void))dlsym((void *)(uintptr_t)handle, "late_read");
    return function ? function() : -1;
}
__attribute__((visibility("default")))
int Java_JavaLateTlsProbe_write(void *env, void *klass, int handle, int value) {
    (void)env; (void)klass;
    void (*function)(int) = (void (*)(int))dlsym((void *)(uintptr_t)handle, "late_write");
    if (!function) return -1;
    function(value);
    return 0;
}
#else
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static int ready, done, phase;
static int (*read_value)(void);
static void (*write_value)(int);
static void (*touch_value)(void);
static uint32_t observed[11];

static void *peer(void *argument) {
    unsigned id = (unsigned)(uintptr_t)argument;
    pthread_mutex_lock(&mutex);
    ready++;
    pthread_cond_broadcast(&condition);
    while (!phase) pthread_cond_wait(&condition, &mutex);
    pthread_mutex_unlock(&mutex);
    observed[1 + id] = (uint32_t)read_value();
    write_value(100 + (int)id);
    touch_value();
    pthread_mutex_lock(&mutex);
    done++;
    pthread_cond_broadcast(&condition);
    while (phase < 2) pthread_cond_wait(&condition, &mutex);
    pthread_mutex_unlock(&mutex);
    observed[3 + id] = (uint32_t)read_value();
    return NULL;
}

int main(void) {
    FILE *events = fopen("/tmp/late-tls-events", "wb");
    if (!events || fclose(events)) return 1;
    pthread_t threads[2];
    for (unsigned i = 0; i < 2; i++)
        if (pthread_create(&threads[i], NULL, peer, (void *)(uintptr_t)i)) return 2;
    pthread_mutex_lock(&mutex);
    while (ready != 2) pthread_cond_wait(&condition, &mutex);
    pthread_mutex_unlock(&mutex);
    void *library = dlopen("/tmp/late-tls.so.wasm", RTLD_NOW);
    if (!library) { fprintf(stderr, "late TLS dlopen: %s\n", dlerror()); return 3; }
    read_value = (int (*)(void))dlsym(library, "late_read");
    write_value = (void (*)(int))dlsym(library, "late_write");
    touch_value = (void (*)(void))dlsym(library, "late_touch");
    if (!read_value || !write_value || !touch_value) return 4;
    write_value(87);
    pthread_mutex_lock(&mutex);
    phase = 1;
    pthread_cond_broadcast(&condition);
    while (done != 2) pthread_cond_wait(&condition, &mutex);
    observed[5] = (uint32_t)read_value();
    observed[8] = dlclose(library) != 0;
    phase = 2;
    pthread_cond_broadcast(&condition);
    pthread_mutex_unlock(&mutex);
    for (unsigned i = 0; i < 2; i++)
        if (pthread_join(threads[i], NULL)) observed[0] |= 1;
    events = fopen("/tmp/late-tls-events", "rb");
    uint32_t values[3] = {0};
    if (events) {
        observed[9] = (uint32_t)fread(values, sizeof(values[0]), 3, events);
        observed[10] = values[0] + values[1];
        (void)fclose(events);
    }
    if (dlclose(library)) observed[0] |= 2;
    library = dlopen("/tmp/late-tls.so.wasm", RTLD_NOW);
    if (!library) return 5;
    read_value = (int (*)(void))dlsym(library, "late_read");
    int (*constructors)(void) = (int (*)(void))dlsym(library, "late_constructors");
    if (!read_value || !constructors) return 6;
    observed[6] = (uint32_t)read_value();
    observed[7] = (uint32_t)constructors();
    if (dlclose(library)) observed[0] |= 4;
    return fwrite(observed, sizeof(observed), 1, stdout) == 1 ? 0 : 7;
}
#endif
