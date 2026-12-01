/* Compiled libc/atfork observer. Assertions live in loader-fork.wast. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <dlfcn.h>
#include <errno.h>

static int ready_pipe[2], gate_pipe[2], child_pipe[2];
static unsigned prepares, parents, children;
static void *library;
static uint32_t observations[40];
static void prepare(void) { prepares++; }
static void parent(void) { parents++; }
static void child(void) { children++; }
static void transfer(int fd, void *data, unsigned length, int writing) {
    unsigned done = 0;
    while (done < length) {
        ssize_t count = writing ? write(fd, (char *)data + done, length - done) :
            read(fd, (char *)data + done, length - done);
        if (count <= 0) _Exit(80);
        done += (unsigned)count;
    }
}
static void *load(void *closing) {
    if (closing) return (void *)(uintptr_t)(unsigned)dlclose(library);
    library = dlopen("/tmp/loader-fork.so.wasm", RTLD_NOW);
    return (void *)(uintptr_t)!library;
}
static void *admission(void *unused) {
    (void)unused;
    pthread_key_t key;
    int status = pthread_key_create(&key, NULL);
    if (!status) status = pthread_key_delete(key);
    return (void *)(uintptr_t)(unsigned)status;
}
int main(void) {
    if (pipe(ready_pipe) || pipe(gate_pipe) || pipe(child_pipe) ||
        pthread_atfork(prepare, parent, child)) return 81;
    char number[24];
    snprintf(number, sizeof(number), "%d", ready_pipe[1]);
    if (setenv("LOADER_FORK_READY", number, 1)) return 82;
    snprintf(number, sizeof(number), "%d", gate_pipe[0]);
    if (setenv("LOADER_FORK_GATE", number, 1)) return 83;
    for (unsigned phase = 0; phase < 2; phase++) {
        prepares = parents = children = 0;
        uint32_t *row = observations + phase * 20;
        pthread_t owner, peer;
        if (pthread_create(&owner, NULL, load, (void *)(uintptr_t)phase)) return 84;
        transfer(ready_pipe[0], row, 3 * sizeof(*row), 0);
        row[3] = prepares == 1;
        row[4] = parents == 1;
        pid_t refused = fork();
        row[5] = refused == -1;
        row[6] = errno;
        row[7] = prepares == 2;
        row[8] = parents == 2 && children == 0;
        /* A distinct thread must acquire admission before the hook resumes.
         * A recursive acquisition by the fork caller would hide a lock leak. */
        row[9] = pthread_create(&peer, NULL, admission, NULL) == 0;
        void *result = (void *)1;
        row[10] = pthread_join(peer, &result) == 0 && result == NULL;
        row[11] = pthread_atfork(NULL, NULL, NULL) == 0;
        char byte = 1;
        transfer(gate_pipe[1], &byte, 1, 1);
        result = (void *)1;
        row[12] = pthread_join(owner, &result) == 0 && result == NULL;
        pid_t pid = fork();
        if (!pid) {
            uint32_t state[2] = {prepares, children};
            transfer(child_pipe[1], state, sizeof(state), 1);
            _Exit(0);
        }
        row[13] = pid > 0;
        if (pid <= 0) return 85;
        uint32_t state[2];
        transfer(child_pipe[0], state, sizeof(state), 0);
        row[14] = state[0] == 3;
        row[15] = state[1] == 1;
        int status = -1;
        row[16] = waitpid(pid, &status, 0) == pid && status == 0;
        row[17] = prepares == 3;
        row[18] = parents == 3;
        row[19] = children == 0;
    }
    return write(1, observations, sizeof(observations)) == sizeof(observations) ? 0 : 86;
}
