/* Staged providers expose only schedule/allocator observation hooks.
 * The companion WAST owns all expected results. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <string.h>
#include <locale.h>
#include <pwd.h>
#include <grp.h>
#include <netdb.h>

extern void __waste_publication_schedule_set(uint32_t *, unsigned);
extern char *textdomain(const char *);
extern unsigned __waste_publication_schedule_waiters(void);
extern uint32_t __waste_publication_live_bytes(void);
extern void __waste_publication_fail_malloc(unsigned);
extern void waste_passwd_set(char *, char *, unsigned, unsigned, char *, char *, char *);
extern void waste_group_set(char *, char *, unsigned, char **);
extern void waste_service_set(char *, char **, int, char *);
extern void waste_identity_set(unsigned, unsigned, unsigned, unsigned, char *);

static uint32_t gate[2], fork_returned, output[18], child_bytes;
static unsigned mode;
static int channel[2];
static char original_env[] = "FORK_STATE=original", published_env[] = "FORK_STATE=published";
static char recovery_env[] = "FORK_STATE=recovery";
static char *members[] = {"member", NULL}, *aliases[] = {"alias", NULL};

static int equal(const char *left, const char *right) { return left && !strcmp(left, right); }
static int observes(const char *name) {
    if (mode < 3) return equal(getenv("FORK_STATE"), name);
    if (mode == 3) return equal(textdomain(NULL), name);
    if (mode == 4) {
        struct passwd *record = getpwuid(1234);
        return record && equal(record->pw_name, name) && record->pw_gid == 2345 &&
            equal(record->pw_dir, "/home/member") && equal(record->pw_shell, "/bin/sh");
    }
    if (mode == 5) {
        struct group *record = getgrgid(2345);
        return record && equal(record->gr_name, name) && record->gr_mem &&
            equal(record->gr_mem[0], "member") && !record->gr_mem[1];
    }
    if (mode == 6) {
        setservent(0);
        struct servent *record = getservent();
        return record && equal(record->s_name, name) && equal(record->s_proto, "tcp") &&
            record->s_aliases && equal(record->s_aliases[0], "alias") && !record->s_aliases[1];
    }
    char hostname[32];
    return !gethostname(hostname, sizeof(hostname)) && equal(hostname, name);
}
static int cursor(void) {
    if (mode == 4) return getpwent() != NULL && getpwent() == NULL;
    if (mode == 5) return getgrent() != NULL && getgrent() == NULL;
    if (mode == 6) { setservent(0); return getservent() != NULL && getservent() == NULL; }
    return 1;
}
static int mutate(char *name) {
    if (mode < 2) return setenv("FORK_STATE", name, 1) == 0;
    if (mode == 2) return putenv(equal(name, "original") ? original_env :
        equal(name, "published") ? published_env : recovery_env) == 0;
    if (mode == 3) return textdomain(name) != NULL;
    if (mode == 4) waste_passwd_set(name, "x", 1234, 2345, "Member", "/home/member", "/bin/sh");
    else if (mode == 5) waste_group_set(name, "x", 2345, members);
    else if (mode == 6) waste_service_set(name, aliases, 17, "tcp");
    else waste_identity_set(getuid(), geteuid(), getgid(), getegid(), name);
    return observes(name);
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
    output[6] = mutate("published");
    return NULL;
}
static void *forker(void *unused) {
    (void)unused;
    pid_t child = fork();
    if (child < 0) _Exit(82);
    if (!child) {
        __waste_publication_schedule_set(NULL, 0);
        uint32_t row[3] = {observes("published"), __waste_publication_live_bytes(), cursor()};
        transfer(channel[1], row, sizeof(row), 1);
        _Exit(0);
    }
    __atomic_store_n(&fork_returned, 1, __ATOMIC_RELEASE);
    uint32_t row[3];
    transfer(channel[0], row, sizeof(row), 0);
    output[8] = row[0]; child_bytes = row[1]; output[16] = row[2];
    int status = -1;
    if (waitpid(child, &status, 0) != child) _Exit(83);
    output[7] = (uint32_t)status;
    return NULL;
}
static void *reuse(void *unused) {
    (void)unused;
    /* A different thread proves admission was released, rather than merely
     * recursively acquired by its previous owner. */
    return (void *)(uintptr_t)!mutate("published");
}
int main(int argc, char **argv) {
    if (argc != 2 || (mode = (unsigned)atoi(argv[1])) >= 9 || pipe(channel)) return 84;
    if (!mutate("original")) return 85;
    __waste_publication_schedule_set(gate, mode);
    pthread_t registration, snapshot;
    output[0] = (uint32_t)pthread_create(&registration, NULL, registrar, NULL);
    if (output[0]) return 86;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    output[1] = (uint32_t)pthread_create(&snapshot, NULL, forker, NULL);
    if (output[1]) return 87;
    for (unsigned tries = 0; !__waste_publication_schedule_waiters() &&
        !__atomic_load_n(&fork_returned, __ATOMIC_ACQUIRE); tries++) {
        if (tries == 10000) return 88;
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
    output[10] = observes("published");
    output[17] = cursor();
    pthread_t peer;
    void *result = (void *)1;
    output[11] = !pthread_create(&peer, NULL, reuse, NULL) &&
        !pthread_join(peer, &result) && !result;
    uint32_t before = __waste_publication_live_bytes();
    __waste_publication_fail_malloc(1);
    errno = 77;
    output[12] = !mutate("recovery");
    output[13] = (uint32_t)errno;
    __waste_publication_fail_malloc(0);
    output[14] = __waste_publication_live_bytes() == before && observes("published");
    if (mode < 2) {
        /* setenv also allocates a replacement vector after its candidate
         * string. Refuse that second allocation and verify both are retired. */
        __waste_publication_fail_malloc(2);
        output[12] &= !mutate("recovery");
        int error = errno;
        __waste_publication_fail_malloc(0);
        output[14] &= error == ENOMEM && __waste_publication_live_bytes() == before && observes("published");
    }
    output[15] = mutate("recovery") && observes("recovery");
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 89;
}
