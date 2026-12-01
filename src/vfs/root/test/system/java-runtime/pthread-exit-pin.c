/* Observe process atexit code leases before/during calls and across fork. */
#include "pthread-exit-pin.h"
#include <pthread.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include <sys/wait.h>
extern void __cxa_finalize(void *);
static struct exit_pin_probe probe;
static unsigned output[36];
static void *drain(void *unused) { (void)unused; __cxa_finalize(NULL); return NULL; }
static void transfer(int fd, unsigned *words, unsigned count, int sending) {
    unsigned at = 0, bytes = count * sizeof(*words);
    while (at < bytes) {
        int status = sending ? write(fd, (char *)words + at, bytes - at) :
            read(fd, (char *)words + at, bytes - at);
        if (status <= 0) _Exit(5);
        at += (unsigned)status;
    }
}
int main(void) {
    errno = 0;
    output[0] = atexit((void (*)(void))(uintptr_t)UINT32_MAX); output[1] = errno;
    void *library = dlopen("/tmp/java-exit-pin.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void (*callback)(void) = (void (*)(void))dlsym(library, "java_exit_pin_callback");
    void (*configure)(struct exit_pin_probe *) =
        (void (*)(struct exit_pin_probe *))dlsym(library, "java_exit_pin_configure");
    if (!library || !callback || !configure) return 2;
    configure(&probe);
    errno = 77;
    output[2] = atexit(callback); output[3] = errno;
    output[4] = dlclose(library); output[5] = errno;
    int descriptors[2], status;
    if (pipe(descriptors)) return 3;
    pid_t child = fork();
    if (child < 0) return 4;
    if (!child) {
        close(descriptors[0]);
        output[6] = dlclose(library); output[7] = errno;
        output[8] = probe.entered;
        probe.release = 1;
        __cxa_finalize(NULL);
        output[9] = probe.entered; output[10] = probe.completed;
        output[11] = dlclose(library); output[12] = probe.teardown;
        transfer(descriptors[1], output + 6, 7, 1);
        _Exit(0);
    }
    close(descriptors[1]); transfer(descriptors[0], output + 6, 7, 0); close(descriptors[0]);
    if (waitpid(child, &status, 0) != child) return 6;
    output[34] = status;
    output[13] = probe.entered; output[14] = probe.teardown;
    pthread_t thread;
    output[15] = pthread_create(&thread, NULL, drain, NULL);
    if (output[15]) return 7;
    for (unsigned i = 0; !__atomic_load_n(&probe.entered, __ATOMIC_ACQUIRE); i++) {
        if (i == 10000) _Exit(8);
        usleep(1000);
    }
    output[16] = probe.entered; output[17] = probe.completed;
    output[18] = dlclose(library); output[19] = errno;
    if (pipe(descriptors)) return 3;
    child = fork();
    if (child < 0) return 4;
    if (!child) {
        close(descriptors[0]);
        output[20] = probe.entered; output[21] = probe.completed;
        output[22] = dlclose(library); output[23] = probe.teardown;
        transfer(descriptors[1], output + 20, 4, 1);
        _Exit(0);
    }
    close(descriptors[1]); transfer(descriptors[0], output + 20, 4, 0); close(descriptors[0]);
    if (waitpid(child, &status, 0) != child) return 6;
    output[35] = status;
    output[24] = probe.teardown;
    output[25] = dlclose(library); output[26] = errno;
    __atomic_store_n(&probe.release, 1, __ATOMIC_RELEASE);
    output[27] = pthread_join(thread, NULL);
    output[28] = probe.entered; output[29] = probe.completed;
    __cxa_finalize(NULL);
    output[33] = probe.entered;
    output[30] = dlclose(library); output[31] = probe.teardown;
    output[32] = dlsym(library, "java_exit_pin_callback") != NULL;
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 9;
}
