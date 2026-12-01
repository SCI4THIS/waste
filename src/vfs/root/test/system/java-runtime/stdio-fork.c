/* Observe real flush/fork ownership; stdio-fork.wast owns assertions. */
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <waste/wait.h>

extern void __waste_stdio_schedule_set(uint32_t *);
extern uint32_t __waste_stdio_live_bytes(void);
extern void __waste_stdio_fail_malloc(unsigned);

static uint32_t gate[4], observed[48], baseline;
static pid_t parent_pid;
static FILE *stream;
static int channel[2];
static unsigned mode;

static void transfer(int descriptor, void *data, unsigned bytes, int writing) {
    unsigned done = 0;
    while (done < bytes) {
        ssize_t count = writing ? write(descriptor, (char *)data + done, bytes - done) :
            read(descriptor, (char *)data + done, bytes - done);
        if (count <= 0) _Exit(4);
        done += (unsigned)count;
    }
}

static void child_result(void) {
    uint32_t result[4];
    __waste_stdio_schedule_set(NULL);
    result[0] = mode == 2 ? 0 : (uint32_t)fclose(stream);
    result[1] = __waste_stdio_live_bytes() - baseline;
    result[2] = (uint32_t)fflush(NULL);
    result[3] = __waste_stdio_live_bytes() - baseline;
    transfer(channel[1], result, sizeof(result), 1);
    _Exit(0);
}

static void *flusher(void *unused) {
    (void)unused;
    int status = fflush(NULL);
    if (getpid() != parent_pid) child_result();
    return (void *)(uintptr_t)(unsigned)status;
}

int main(void) {
    for (mode = 0; mode < 3; mode++) {
        uint32_t *row = observed + mode * 12;
        row[0] = mode;
        parent_pid = getpid();
        for (unsigned i = 0; i < 4; i++) gate[i] = 0;
        gate[2] = mode == 1;
        if (pipe(channel)) return 2;
        baseline = __waste_stdio_live_bytes();
        stream = fopen("/tmp/stdio-fork-data", "w+");
        if (!stream) return 3;
        __waste_stdio_schedule_set(gate);
        pthread_t thread;
        row[1] = (uint32_t)pthread_create(&thread, NULL, flusher, NULL);
        if (row[1]) return 5;
        while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
            waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
        row[2] = 1;
        if (mode == 2 && fclose(stream)) return 6;
        pid_t child;
        if (mode == 1) {
            while (!(child = (pid_t)__atomic_load_n(gate + 3, __ATOMIC_ACQUIRE))) usleep(1000);
        } else {
            child = fork();
            if (!child) child_result();
        }
        if (child < 0) return 7;
        transfer(channel[0], row + 3, 4 * sizeof(*row), 0);
        int status = -1;
        if (waitpid(child, &status, 0) != child) return 8;
        row[7] = (uint32_t)status;
        row[8] = __waste_stdio_live_bytes() > baseline;
        __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
        waste_wake_word(gate + 1, 1);
        void *result = NULL;
        row[9] = (uint32_t)pthread_join(thread, &result) | (uint32_t)(uintptr_t)result;
        __waste_stdio_schedule_set(NULL);
        if (mode != 2) {
            row[10] = fwrite("ok", 1, 2, stream) != 2;
            row[10] |= (uint32_t)fclose(stream);
        }
        row[11] = __waste_stdio_live_bytes() - baseline;
        close(channel[0]); close(channel[1]);
    }
    uint32_t *row = observed + 36;
    row[0] = 3;
    baseline = __waste_stdio_live_bytes();
    stream = fopen("/tmp/stdio-fork-data", "w+");
    if (!stream) return 9;
    uint32_t before = __waste_stdio_live_bytes();
    __waste_stdio_fail_malloc(1);
    row[3] = fflush(NULL) == EOF;
    row[4] = (uint32_t)errno;
    __waste_stdio_fail_malloc(0);
    row[5] = __waste_stdio_live_bytes() == before;
    row[6] = (uint32_t)fflush(NULL);
    row[7] = (uint32_t)fclose(stream);
    row[8] = __waste_stdio_live_bytes() - baseline;
    return write(1, observed, sizeof(observed)) == sizeof(observed) ? 0 : 10;
}
