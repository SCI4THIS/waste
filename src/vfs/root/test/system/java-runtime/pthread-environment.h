#ifndef JAVA_ENVIRONMENT_PROBE_H
#define JAVA_ENVIRONMENT_PROBE_H
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

struct environment_probe { unsigned ready, start, rows[4][6]; };
struct environment_argument { struct environment_probe *probe; unsigned index; };
static void *environment_probe_worker(void *pointer) {
    struct environment_argument *arg = (struct environment_argument *)pointer;
    unsigned id = arg->index, *row = arg->probe->rows[id];
    char name[] = "WASTE_ENV_0", value[1024];
    name[10] = '0' + id;
    memset(value, 'k', sizeof(value));
    value[0] = '0' + id; value[2] = '='; value[1023] = 0;
    const char *first = NULL;
    errno = 80 + id;
    __atomic_add_fetch(&arg->probe->ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&arg->probe->start, __ATOMIC_ACQUIRE)) usleep(1000);
    for (unsigned round = 0; round < 48; round++) {
        value[0] = '0' + id; value[1] = 'a' + round % 3;
        if (!setenv(name, value, 1)) row[0]++; else row[3]++;
        value[0] = '!';
        const char *stored = getenv(name);
        int valid = stored && stored[0] == (char)('0' + id) &&
            stored[1] == (char)('a' + round % 3) && stored[2] == '=' && !stored[1023];
        if (valid) for (unsigned at = 3; at < 1023; at++) if (stored[at] != 'k') valid = 0;
        if (valid) row[1]++; else row[3]++;
        if (!round) first = stored;
        if (setenv("WASTE_ENV_SHARED", id & 1 ? "left" : "right", 1)) row[3]++;
        const char *shared = getenv("WASTE_ENV_SHARED");
        if (!shared || (strcmp(shared, "left") && strcmp(shared, "right"))) row[3]++;
        if (!(round % 8)) {
            if (!unsetenv(name) && !getenv(name)) row[2]++; else row[3]++;
            value[0] = '0' + id;
            if (setenv(name, value, 1)) row[3]++;
        }
        usleep(1000);
    }
    row[4] = errno;
    row[5] = first && first[0] == (char)('0' + id) && first[1] == 'a' &&
        first[1022] == 'k' && !first[1023];
    return (void *)(uintptr_t)(700 + id);
}
#endif
