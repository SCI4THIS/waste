/* Observe atomic libc state and exclusive temporary-file admission at fork. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>

extern void __waste_counter_schedule_set(uint32_t *, unsigned);
extern void __waste_counter_arm(void);
extern void __waste_counter_reset(uint32_t);
extern void __waste_counter_repeat(unsigned);
extern unsigned __waste_counter_attempts(void);
/* Retained compatibility export; new callers should use exclusive creation. */
extern char *mktemp(char *);

static uint32_t gate[2], output[24], peer_random;
static unsigned mode;
static int peer_fd = -1;
static char peer_name[] = "/tmp/counter-schedule-XXXXXX";

static uint32_t next_random(uint32_t value) {
    value ^= value << 13; value ^= value >> 17; value ^= value << 5;
    return value;
}
static void candidate(char *name, const char *prefix, uint32_t value) {
    strcpy(name, prefix);
    unsigned length = (unsigned)strlen(name);
    for (unsigned i = 0; i < 6; i++) {
        name[length - i - 1] = (char)('a' + value % 26); value /= 26;
    }
}
static int named(const char *name, const char *prefix, uint32_t value) {
    char expected[80]; candidate(expected, prefix, value);
    return !strcmp(name, expected);
}
static void transfer(int fd, void *data, unsigned size, int sending) {
    unsigned done = 0;
    while (done < size) {
        ssize_t n = sending ? write(fd, (char *)data + done, size - done) :
            read(fd, (char *)data + done, size - done);
        if (n <= 0) _Exit(80);
        done += (unsigned)n;
    }
}
static void *worker(void *unused) {
    (void)unused;
    __waste_counter_arm();
    if (mode < 2) peer_random = (uint32_t)rand();
    else if (mode == 2) srand(123);
    else if (mode == 6) mktemp(peer_name);
    else peer_fd = mkostemp(peer_name, O_CLOEXEC);
    return NULL;
}
static int original(const char *path, uint64_t inode) {
    struct stat info;
    unsigned char byte = 0;
    int fd = open(path, O_RDONLY);
    int okay = fd >= 0 && !fstat(fd, &info) && info.st_ino == inode &&
        (info.st_mode & 0777) == 0640 && info.st_size == 1 &&
        read(fd, &byte, 1) == 1 && byte == 0x5a;
    if (fd >= 0) close(fd);
    return okay;
}
static uint64_t occupy(const char *path) {
    struct stat info;
    unsigned char byte = 0x5a;
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0640);
    if (fd < 0 || write(fd, &byte, 1) != 1 || fstat(fd, &info) || close(fd)) _Exit(81);
    return info.st_ino;
}
static unsigned descriptors(void) {
    unsigned count = 0;
    for (int fd = 0; fd < sysconf(_SC_OPEN_MAX); fd++)
        count += fcntl(fd, F_GETFD) >= 0;
    return count;
}

int main(int argc, char **argv) {
    if (argc != 2 || (mode = (unsigned)atoi(argv[1])) > 6) return 82;
    umask(0);
    int channel[2];
    if (pipe(channel)) return 83;
    srand(7);
    __waste_counter_reset(mode == 4 ? UINT32_MAX - 1 : 0);
    __waste_counter_schedule_set(gate, mode);
    pthread_t peer;
    output[0] = pthread_create(&peer, NULL, worker, NULL) == 0;
    if (!output[0]) return 84;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    output[1] = gate[0] == 1;
    char name[80], collision[80];
    uint64_t inode = 0;
    if (!mode) srand(123); /* Invalidate the suspended rand's loaded state. */
    if (mode == 5) {
        candidate(collision, "/tmp/counter-schedule-XXXXXX", 1);
        inode = occupy(collision);
    }
    if (mode == 6) {
        strcpy(name, "/tmp/counter-other-XXXXXX"); mktemp(name);
        output[1] &= named(name, "/tmp/counter-other-XXXXXX", 1);
    }
    uint32_t state = mode == 1 ? next_random(7) : 123;
    uint32_t child_first = mode == 4 ? 0 : 2;
    pid_t child = fork();
    if (child < 0) return 85;
    if (!child) {
        __waste_counter_schedule_set(NULL, 0);
        uint32_t row[4];
        if (mode < 3) {
            row[0] = (uint32_t)rand() == (next_random(state) & 0x7fffffffU);
            row[1] = (uint32_t)rand() == (next_random(next_random(state)) & 0x7fffffffU);
            srand(999); /* This must not replace the parent's PRNG state. */
            row[2] = (uint32_t)rand() == (next_random(999) & 0x7fffffffU);
            row[3] = 1;
        } else {
            strcpy(name, "/tmp/counter-child-XXXXXX");
            int fd = mkstemp(name);
            row[0] = fd >= 0 && named(name, "/tmp/counter-child-XXXXXX", child_first);
            if (fd >= 0) { close(fd); unlink(name); }
            strcpy(name, "/tmp/counter-child-next-XXXXXX"); mktemp(name);
            row[1] = named(name, "/tmp/counter-child-next-XXXXXX", child_first + 1);
            __waste_counter_reset(9876);
            strcpy(name, "/tmp/counter-private-XXXXXX"); mktemp(name);
            row[2] = named(name, "/tmp/counter-private-XXXXXX", 9877);
            row[3] = mode != 5 || original(collision, inode);
        }
        transfer(channel[1], row, sizeof(row), 1);
        _Exit(0);
    }
    uint32_t row[4];
    transfer(channel[0], row, sizeof(row), 0);
    for (unsigned i = 0; i < 4; i++) output[2 + i] = row[i];
    int status = -1;
    output[6] = waitpid(child, &status, 0) == child && status == 0;
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    output[7] = pthread_join(peer, NULL) == 0;
    __waste_counter_schedule_set(NULL, 0);
    if (mode < 3) {
        output[8] = mode == 2 || peer_random == (next_random(mode ? 7 : 123) & 0x7fffffffU);
        if (!mode) state = next_random(123);
        output[9] = (uint32_t)rand() == (next_random(state) & 0x7fffffffU);
        output[10] = (uint32_t)rand() == (next_random(next_random(state)) & 0x7fffffffU);
        output[11] = 1;
    } else {
        uint32_t expected_peer = mode == 4 ? UINT32_MAX : mode >= 5 ? 2 : 1;
        uint32_t expected_next = mode == 4 ? 0 : mode >= 5 ? 3 : 2;
        output[8] = (mode == 6 || peer_fd >= 0) &&
            named(peer_name, "/tmp/counter-schedule-XXXXXX", expected_peer);
        strcpy(name, "/tmp/counter-parent-XXXXXX"); mktemp(name);
        output[9] = named(name, "/tmp/counter-parent-XXXXXX", expected_next);
        strcpy(name, "/tmp/counter-parent-next-XXXXXX"); mktemp(name);
        output[10] = named(name, "/tmp/counter-parent-next-XXXXXX", expected_next + 1);
        output[11] = mode != 5 || original(collision, inode);
        if (peer_fd >= 0) { close(peer_fd); unlink(peer_name); }
        if (mode == 5) unlink(collision);
    }
    close(channel[0]); close(channel[1]);

    /* Existing inode/data/mode must survive even with a repeated candidate. */
    __waste_counter_reset(2000);
    candidate(collision, "/tmp/counter-collision-XXXXXX", 2001);
    inode = occupy(collision);
    strcpy(name, "/tmp/counter-collision-XXXXXX");
    int fd = mkostemp(name, O_CLOEXEC);
    output[12] = fd >= 0 && named(name, "/tmp/counter-collision-XXXXXX", 2002);
    output[13] = original(collision, inode);
    struct stat info;
    output[14] = fd >= 0 && !fstat(fd, &info) && info.st_size == 0 &&
        (info.st_mode & 0777) == 0600 && lseek(fd, 0, SEEK_CUR) == 0;
    output[15] = fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0;
    if (fd >= 0) { close(fd); unlink(name); }
    unlink(collision);
    strcpy(name, "/tmp/counter-invalid-XXXXX"); errno = 0;
    output[16] = mkstemp(name) == -1 && errno == EINVAL &&
        !strcmp(name, "/tmp/counter-invalid-XXXXX");

    candidate(collision, "/tmp/counter-full-XXXXXX", 4001);
    inode = occupy(collision);
    unsigned before = descriptors();
    __waste_counter_reset(4000);
    /* Force repeated collisions without consuming the bounded guest VFS's
     * pathname reserve with 256 additional entries. The staged hook resets
     * only the private name counter before each real open attempt. */
    __waste_counter_repeat(1);
    strcpy(name, "/tmp/counter-full-XXXXXX"); errno = 0;
    output[17] = mkstemp(name) == -1 && errno == EEXIST;
    output[18] = named(name, "/tmp/counter-full-XXXXXX", 4001) &&
        __waste_counter_attempts() == 256;
    __waste_counter_repeat(0);
    output[19] = before == descriptors();
    output[20] = original(collision, inode);
    strcpy(name, "/tmp/counter-full-XXXXXX");
    fd = mkstemp(name);
    output[21] = fd >= 0 && named(name, "/tmp/counter-full-XXXXXX", 4002);
    output[22] = fd >= 0 && !fstat(fd, &info) && info.st_size == 0 &&
        (info.st_mode & 0777) == 0600 && lseek(fd, 0, SEEK_CUR) == 0;
    if (fd >= 0) { close(fd); unlink(name); }
    unlink(collision);
    output[23] = before == descriptors();
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 86;
}
