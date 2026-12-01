#ifndef JAVA_LIBC_STATE_PROBE_H
#define JAVA_LIBC_STATE_PROBE_H
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <locale.h>
#include <langinfo.h>
#include <dlfcn.h>
#ifdef __cplusplus
extern "C" {
#endif
char *textdomain(const char *);
char *tgoto(const char *, int, int);
#ifdef __cplusplus
}
#endif
struct libc_state_probe {
    unsigned ready, start, arrived, generation, rows[4][11], draws[4][32];
    uintptr_t time_pointers[4], error_pointers[4], cursor_pointers[4];
    char paths[4][32][32];
    const char *domains[4];
    void *library;
};
struct libc_state_argument { struct libc_state_probe *probe; unsigned index; };
static void state_barrier(struct libc_state_probe *probe) {
    unsigned generation = __atomic_load_n(&probe->generation, __ATOMIC_ACQUIRE);
    if (__atomic_add_fetch(&probe->arrived, 1, __ATOMIC_ACQ_REL) == 4) {
        __atomic_store_n(&probe->arrived, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&probe->generation, 1, __ATOMIC_RELEASE);
    } else while (__atomic_load_n(&probe->generation, __ATOMIC_ACQUIRE) == generation) usleep(1000);
}
static void *libc_state_worker(void *pointer) {
    struct libc_state_argument *argument = (struct libc_state_argument *)pointer;
    struct libc_state_probe *probe = argument->probe;
    unsigned id = argument->index, *row = probe->rows[id];
    time_t epoch = id * 86400;
    struct tm *held = gmtime(&epoch);
    probe->time_pointers[id] = (uintptr_t)held;
    errno = 80 + id;
    __atomic_add_fetch(&probe->ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&probe->start, __ATOMIC_ACQUIRE)) usleep(1000);
    for (unsigned round = 0; round < 32; round++) {
        char tokens[] = "a,b,c"; tokens[0] += id;
        char *first = strtok(tokens, ",");
        usleep(1000);
        char *second = strtok(NULL, ",");
        usleep(1000);
        char *third = strtok(NULL, ",");
        row[0] += first && first[0] == (char)('a' + id) && !first[1] &&
            second && !strcmp(second, "b") && third && !strcmp(third, "c") && !strtok(NULL, ",");
        struct tm local;
        time_t timer = 946684800LL + (id + 1) * 12622780800LL + round * 2678400LL;
        row[2] += gmtime_r(&timer, &local) == &local;
        row[3] += mktime(&local) == timer;
        row[1] += held && held->tm_year == 70 && held->tm_mday == (int)id + 1 && held->tm_yday == (int)id;
        const struct lconv *locale = localeconv();
        row[4] += !strcmp(setlocale(LC_ALL, NULL), "C.UTF-8") &&
            !strcmp(nl_langinfo(CODESET), "UTF-8") && !strcmp(nl_langinfo(ABMON_1), "Jan") &&
            !strcmp(nl_langinfo(ABMON_12), "Dec") && !strcmp(locale->decimal_point, ".");
        (void)dlerror();
        if (id & 1) (void)dlsym(probe->library, "no_such_state_symbol");
        state_barrier(probe);
        (void)dlsym(probe->library, "java_libc_state_worker");
        state_barrier(probe);
        const char *error = dlerror();
        row[5] += ((error != NULL) == (id & 1)) && !dlerror();
        state_barrier(probe);
        const char *message = strerror(400 + id);
        probe->error_pointers[id] = (uintptr_t)message;
        const char *cursor = tgoto("%d;%d", id, id + 4);
        probe->cursor_pointers[id] = (uintptr_t)cursor;
        char name[] = "worker-0"; name[7] += id;
        const char *domain = textdomain(name);
        probe->domains[id] = domain;
        name[0] = '!';
        usleep(1000);
        const char *selected = textdomain(NULL);
        row[9] += domain && !strncmp(domain, "worker-", 7) && domain[7] == (char)('0' + id) && !domain[8] &&
            selected && !strncmp(selected, "worker-", 7) && selected[7] >= '0' && selected[7] <= '3';
        row[6] += message && !strncmp(message, "errno 40", 8) && message[8] == (char)('0' + id) && !message[9];
        row[7] += cursor && cursor[0] == (char)('4' + id) && cursor[1] == ';' && cursor[2] == (char)('0' + id) && !cursor[3];
        probe->draws[id][round] = (unsigned)rand();
        char *path = probe->paths[id][round];
        strcpy(path, "/tmp/state-XXXXXX");
        int fd = mkstemp(path);
        unsigned marker = ((id + 1) << 16) | round, observed = 0;
        if (fd >= 0) {
            row[10] += write(fd, &marker, 4) == 4 && lseek(fd, 0, SEEK_SET) == 0 &&
                read(fd, &observed, 4) == 4 && observed == marker;
            close(fd);
        }
    }
    row[8] = errno;
    return (void *)(uintptr_t)(600 + id);
}
#endif
