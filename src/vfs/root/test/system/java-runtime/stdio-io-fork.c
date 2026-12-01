/* Paused I/O completion, EOF/errors, seek, caller/peer fork and cancellation.
 * WAST owns the assertions; staged hooks only force the named boundaries. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <sys/wait.h>
#include <errno.h>
#include <limits.h>
extern void __waste_stdio_io_schedule_set(uint32_t *, unsigned);
static uint32_t gate[4], fork_done, output[20];
static int channel[2], data_pipe[2], worker_value = INT_MIN, worker_errno;
static unsigned mode;
static pid_t parent_pid;
static FILE *stream;

static void transfer(int fd, void *data, unsigned bytes, int writing) {
    unsigned done = 0;
    while (done < bytes) {
        ssize_t count = writing ? write(fd, (char *)data + done, bytes - done) :
            read(fd, (char *)data + done, bytes - done);
        if (count <= 0) _Exit(81);
        done += (unsigned)count;
    }
}
static void child_row(uint32_t *row, int has_first, int first) {
    row[0] = ferror(stream) == (mode == 2 || mode == 3);
    row[1] = feof(stream) == (mode == 1);
    long position = ftell(stream);
    row[4] = position == (mode == 4 ? 2 : mode == 1 ? 2 :
        mode == 2 || mode == 3 || mode == 5 || mode == 7 || mode == 9 ? -1 : has_first ? 1 : 0);
    if (mode == 7 || mode == 9) {
        char bytes[] = "ab";
        transfer(data_pipe[1], bytes, 2, 1);
    }
    int value = has_first ? first : mode == 3 ? fputc('x', stream) : fgetc(stream);
    row[2] = value == (mode == 1 || mode == 2 || mode == 3 ? EOF : mode == 4 ? 'c' : mode == 5 ? 'X' : 'a');
    row[3] = mode == 3 ? ferror(stream) != 0 :
        fgetc(stream) == (mode == 1 || mode == 2 ? EOF : mode == 4 ? 'd' : 'b');
    row[5] = mode == 7 || mode == 9 ? !feof(stream) :
        mode == 3 ? ferror(stream) != 0 : mode == 5 ? fgetc(stream) == 'c' : fgetc(stream) == EOF;
    row[6] = ferror(stream) == (mode == 2 || mode == 3);
    int closed = fclose(stream);
    row[7] = mode == 2 || mode == 3 ? closed == EOF && errno == EBADF : closed == 0;
}
static void *worker(void *unused) {
    (void)unused;
    worker_value = mode == 3 ? fputc('x', stream) : mode == 4 || mode == 5 ?
        fseek(stream, 2, SEEK_SET) : fgetc(stream);
    worker_errno = errno;
    if (getpid() != parent_pid) {
        uint32_t row[8];
        child_row(row, 1, worker_value);
        transfer(channel[1], row, sizeof(row), 1);
        _Exit(0);
    }
    return NULL;
}
static void collect(pid_t child) {
    if (child < 0) _Exit(82);
    transfer(channel[0], output + 4, 8 * sizeof(*output), 0);
    int status = -1;
    if (waitpid(child, &status, 0) != child) _Exit(83);
    output[12] = (uint32_t)status;
    __atomic_store_n(&fork_done, 1, __ATOMIC_RELEASE);
    waste_wake_word(&fork_done, 1);
}
static void *forker(void *unused) {
    (void)unused;
    pid_t child = fork();
    if (!child) {
        __waste_stdio_io_schedule_set(NULL, 0);
        uint32_t row[8];
        child_row(row, 0, 0);
        transfer(channel[1], row, sizeof(row), 1);
        _Exit(0);
    }
    collect(child);
    return NULL;
}
int main(int argc, char **argv) {
    if (argc != 2 || (mode = (unsigned)atoi(argv[1])) >= 10 || pipe(channel)) return 84;
    parent_pid = getpid();
    if (mode == 5 || mode == 7 || mode == 9) {
        if (pipe(data_pipe) || !(stream = fdopen(data_pipe[0], "r"))) return 85;
        if (mode == 5 && write(data_pipe[1], "abcd", 4) != 4) return 86;
    } else {
        if (!(stream = fopen("/tmp/stdio-io-data", "w+")) ||
            fwrite(mode == 4 ? "abcd" : "ab", 1, mode == 4 ? 4 : 2, stream) != (mode == 4 ? 4u : 2u) ||
            fseek(stream, 0, SEEK_SET)) return 87;
    }
    if (mode == 1 && fseek(stream, 2, SEEK_SET)) return 88;
    if ((mode == 2 || mode == 3) && close(fileno(stream))) return 89;
    if ((mode == 4 || mode == 5) && (fgetc(stream) != 'a' || ungetc('X', stream) != 'X')) return 90;
    __waste_stdio_io_schedule_set(gate, mode);
    pthread_t reading, snapshot;
    output[0] = (uint32_t)pthread_create(&reading, NULL, worker, NULL);
    if (output[0]) return 91;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    if (mode == 6) {
        pid_t child;
        while (!(child = (pid_t)__atomic_load_n(gate + 2, __ATOMIC_ACQUIRE))) usleep(1000);
        collect(child);
    } else {
        output[1] = (uint32_t)pthread_create(&snapshot, NULL, forker, NULL);
        if (output[1]) return 92;
        while (!__atomic_load_n(&fork_done, __ATOMIC_ACQUIRE))
            waste_wait_word(&fork_done, 0, WASTE_WAIT_CLOCK_NONE, 0);
    }
    output[19] = __atomic_load_n(&fork_done, __ATOMIC_ACQUIRE);
    if ((mode == 8 || mode == 9) && pthread_cancel(reading)) return 93;
    if ((mode == 7 || mode == 9) && write(data_pipe[1], "cd", 2) != 2) return 94;
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    void *result = (void *)1;
    output[2] = (uint32_t)pthread_join(reading, &result);
    if (mode != 6) output[3] = (uint32_t)pthread_join(snapshot, NULL);
    __waste_stdio_io_schedule_set(NULL, 0);
    output[18] = result == (mode == 8 || mode == 9 ? PTHREAD_CANCELED : NULL);
    output[13] = mode == 8 || mode == 9 ? worker_value == INT_MIN :
        mode == 1 || mode == 2 || mode == 3 ? worker_value == EOF :
        mode == 4 ? worker_value == 0 : mode == 5 ? worker_value == -1 && worker_errno == ESPIPE :
        worker_value == (mode == 7 ? 'c' : 'a');
    output[15] = ferror(stream) == (mode == 2 || mode == 3);
    output[16] = feof(stream) == (mode == 1);
    if (mode == 3) output[14] = ferror(stream) != 0;
    else {
        int next = fgetc(stream);
        output[14] = next == (mode == 1 || mode == 2 ? EOF : mode == 4 ? 'c' :
            mode == 5 ? 'X' : mode == 7 ? 'd' : mode == 8 ? 'a' : mode == 9 ? 'c' : 'b');
        if (mode == 8 || mode == 9) output[14] &= fgetc(stream) == (mode == 8 ? 'b' : 'd');
    }
    int closed = fclose(stream);
    output[17] = mode == 2 || mode == 3 ? closed == EOF && errno == EBADF : closed == 0;
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 95;
}
