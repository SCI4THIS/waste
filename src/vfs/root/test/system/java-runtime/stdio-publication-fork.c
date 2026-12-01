/* Force FILE creation, buffer replacement and close retirement across fork. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>

extern void __waste_publication_schedule_set(uint32_t *, unsigned);
extern unsigned __waste_publication_schedule_waiters(void);
extern uint32_t __waste_publication_live_bytes(void);
extern void __waste_publication_fail_malloc(unsigned);
extern FILE *__waste_publication_stream(int);
extern FILE *waste_fmemopen(void *, unsigned, unsigned, unsigned);

static uint32_t gate[2], fork_returned, output[20], child_bytes;
static unsigned mode;
static int channel[2], stream_fd = -1;
static char buffer[32], content[32];
static FILE *stream;

static int observes(void) {
    FILE *file = __waste_publication_stream(stream_fd);
    if (mode == 5) return !file && fcntl(stream_fd, F_GETFD) == -1 && errno == EBADF;
    if (!file) return 0;
    if (mode == 1 || mode == 2) return fileno(file) == stream_fd && fcntl(stream_fd, F_GETFD) >= 0;
    return !fseek(file, 0, SEEK_SET) && fwrite(content, 1, sizeof(content), file) == sizeof(content);
}
static void transfer(int fd, void *data, unsigned length, int sending) {
    unsigned done = 0;
    while (done < length) {
        ssize_t count = sending ? write(fd, (char *)data + done, length - done) :
            read(fd, (char *)data + done, length - done);
        if (count <= 0) _Exit(81);
        done += (unsigned)count;
    }
}
static void *registrar(void *unused) {
    (void)unused;
    if (mode == 0) stream = waste_fmemopen(buffer, sizeof(buffer), 0, 2);
    else if (mode == 1) stream = fdopen(stream_fd, "w+");
    else if (mode == 2) stream = fopen("/tmp/publication-data", "w+");
    else if (mode == 5) { output[6] = fclose(stream) == 0; return NULL; }
    else { output[6] = setvbuf(stream, NULL, _IOFBF, 32) == 0; return NULL; }
    output[6] = stream != NULL;
    return NULL;
}
static void *forker(void *unused) {
    (void)unused;
    pid_t child = fork();
    if (child < 0) _Exit(82);
    if (!child) {
        __waste_publication_schedule_set(NULL, 0);
        uint32_t row[2] = {observes(), __waste_publication_live_bytes()};
        transfer(channel[1], row, sizeof(row), 1);
        _Exit(0);
    }
    __atomic_store_n(&fork_returned, 1, __ATOMIC_RELEASE);
    uint32_t row[2];
    transfer(channel[0], row, sizeof(row), 0);
    output[8] = row[0]; child_bytes = row[1];
    int status = -1;
    if (waitpid(child, &status, 0) != child) _Exit(83);
    output[7] = (uint32_t)status;
    return NULL;
}
static void *reuse(void *unused) {
    (void)unused;
    pthread_key_t key;
    int status = pthread_key_create(&key, NULL);
    if (!status) status = pthread_key_delete(key);
    return (void *)(uintptr_t)(unsigned)status;
}
static unsigned descriptors(void) {
    unsigned count = 0;
    for (int fd = 0; fd < sysconf(_SC_OPEN_MAX); fd++)
        count += fcntl(fd, F_GETFD) >= 0;
    return count;
}
static void *cancel_open(void *unused) {
    (void)unused;
    if (mode != 2) {
        __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
        waste_wake_word(gate, 1);
        while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
            waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
    }
    return fopen("/tmp/publication-cancel", "w+");
}
int main(int argc, char **argv) {
    if (argc != 2 || (mode = (unsigned)atoi(argv[1])) >= 6 || pipe(channel)) return 84;
    if (mode == 1 || mode == 2 || mode == 5) {
        stream_fd = open("/tmp/publication-data", O_CREAT | O_RDWR, 0600);
        if (stream_fd < 0) return 85;
        if (mode == 2 && close(stream_fd)) return 86;
        if (mode == 5 && !(stream = fdopen(stream_fd, "w+"))) return 87;
    } else if (mode >= 3) {
        stream = waste_fmemopen(buffer, 16, 0, 2);
        if (!stream || setvbuf(stream, NULL, _IOFBF, 16)) return 88;
    }
    __waste_publication_schedule_set(gate, mode);
    pthread_t registration, snapshot;
    output[0] = (uint32_t)pthread_create(&registration, NULL, registrar, NULL);
    if (output[0]) return 89;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    output[1] = (uint32_t)pthread_create(&snapshot, NULL, forker, NULL);
    if (output[1]) return 90;
    for (unsigned tries = 0; !__waste_publication_schedule_waiters() &&
        !__atomic_load_n(&fork_returned, __ATOMIC_ACQUIRE); tries++) {
        if (tries == 10000) return 91;
        usleep(1000);
    }
    output[2] = __waste_publication_schedule_waiters() != 0;
    output[3] = __atomic_load_n(&fork_returned, __ATOMIC_ACQUIRE);
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    output[4] = (uint32_t)pthread_join(registration, NULL);
    output[5] = (uint32_t)pthread_join(snapshot, NULL);
    __waste_publication_schedule_set(NULL, 0);
    output[9] = child_bytes == __waste_publication_live_bytes();
    output[17] = mode == 5 || (stream && !ferror(stream));
    output[10] = observes();
    pthread_t peer;
    void *result = (void *)1;
    output[11] = !pthread_create(&peer, NULL, reuse, NULL) &&
        !pthread_join(peer, &result) && !result;
    uint32_t before = __waste_publication_live_bytes();
    unsigned fds = descriptors();
    __waste_publication_fail_malloc(1);
    errno = 77;
    FILE *failed = fopen("/tmp/publication-refusal", "w+");
    output[12] = failed == NULL;
    output[13] = (uint32_t)errno;
    __waste_publication_fail_malloc(0);
    output[14] = before == __waste_publication_live_bytes();
    output[15] = fds == descriptors();
    __waste_publication_fail_malloc(2);
    failed = fopen("/tmp/publication-refusal", "w+");
    int rejected = failed == NULL && errno == ENOMEM;
    __waste_publication_fail_malloc(0);
    rejected = rejected && before == __waste_publication_live_bytes() && fds == descriptors();
    FILE *retry = fopen("/tmp/publication-refusal", "w+");
    output[16] = rejected && retry && !fclose(retry) && before == __waste_publication_live_bytes() &&
        fds == descriptors();
    if (mode != 5 && stream && fclose(stream)) return 92;
    /* Entry cancellation must allocate nothing. Mode 2 instead requests it
     * after raw open, before FILE publication; cleanup must close the now
     * published stream after admission has been released. */
    before = __waste_publication_live_bytes();
    fds = descriptors();
    gate[0] = gate[1] = 0;
    if (mode == 2) __waste_publication_schedule_set(gate, 2);
    if (pthread_create(&peer, NULL, cancel_open, NULL)) return 94;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    int requested = pthread_cancel(peer) == 0;
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    result = NULL;
    output[18] = requested && !pthread_join(peer, &result) && result == PTHREAD_CANCELED;
    __waste_publication_schedule_set(NULL, 0);
    output[19] = before == __waste_publication_live_bytes() && fds == descriptors();
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 93;
}
