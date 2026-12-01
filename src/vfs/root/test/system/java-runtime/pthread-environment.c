/* Capture observations only; canonical WAST owns the expected results. */
#include "pthread-environment.h"
#include <dlfcn.h>
#include <sys/wait.h>

extern int32_t waste_heap_end(void); /* Private probe observation. */
static unsigned output[110];
static struct environment_probe context;
static void *blocks[512];
static unsigned snapshot_stop, snapshot_rounds, snapshot_errors;

static int snapshot_valid(void) {
    unsigned seen[24] = {0}, entries = 0, tail = 0;
    for (char **entry = environ; entry && *entry; entry++) {
        if (++entries > 512) return 0;
        if (!strcmp(*entry, "SNAP_TAIL=kept")) tail++;
        if (strncmp(*entry, "SNAP_KEY_", 9)) continue;
        unsigned index = (unsigned)((*entry)[9] - 'a');
        if (index >= 24 || strcmp(*entry + 10, "=kept") || seen[index]++) return 0;
    }
    unsigned missing = 0;
    for (unsigned i = 0; i < 24; i++) if (!seen[i]) missing++;
    if (missing > 1 || tail != 1) return 0;
    const char *value = getenv("SNAP_MUTATING");
    if (value && strcmp(value, "first") && strcmp(value, "second")) return 0;
    /* Exercise copied free-list links and boundary tags after peer allocation. */
    void *allocations[16];
    unsigned allocated = 0;
    while (allocated < 16) {
        allocations[allocated] = malloc(37 + allocated * 19);
        if (!allocations[allocated]) break;
        memset(allocations[allocated], (int)allocated, 37 + allocated * 19);
        allocated++;
    }
    int valid = allocated == 16;
    while (allocated) {
        allocated--;
        unsigned char *bytes = allocations[allocated];
        for (unsigned i = 0; i < 37 + allocated * 19; i++)
            if (bytes[i] != allocated) valid = 0;
        free(bytes);
    }
    return valid;
}

static void *snapshot_worker(void *unused) {
    (void)unused;
    unsigned round = 0;
    while (!__atomic_load_n(&snapshot_stop, __ATOMIC_ACQUIRE)) {
        char name[] = "SNAP_KEY_a";
        name[9] += round % 24;
        if (unsetenv(name) || setenv(name, "kept", 1) ||
            setenv("SNAP_MUTATING", round & 1 ? "first" : "second", 1)) snapshot_errors++;
        round++;
        __atomic_store_n(&snapshot_rounds, round, __ATOMIC_RELEASE);
    }
    return (void *)(uintptr_t)1;
}

static void snapshot_probe(void) {
    /* Rotate removals through the vector so each round shifts live entries. */
    if (setenv("SNAP_MUTATING", "first", 1)) return;
    for (unsigned i = 0; i < 24; i++) {
        char name[] = "SNAP_KEY_a";
        name[9] += i;
        if (setenv(name, "kept", 1)) return;
    }
    if (setenv("SNAP_TAIL", "kept", 1)) return;
    pthread_t peer;
    output[104] = pthread_create(&peer, NULL, snapshot_worker, NULL);
    if (output[104]) return;
    unsigned previous = 0;
    for (unsigned round = 0; round < 8; round++) {
        unsigned current;
        do {
            usleep(1000);
            current = __atomic_load_n(&snapshot_rounds, __ATOMIC_ACQUIRE);
        } while (current == previous);
        previous = current;
        pid_t child = fork();
        if (!child) _Exit(snapshot_valid() ? 0 : 9);
        int status = -1;
        if (child > 0 && waitpid(child, &status, 0) == child && status == 0) output[105]++;
    }
    __atomic_store_n(&snapshot_stop, 1, __ATOMIC_RELEASE);
    void *result = NULL;
    output[107] = !pthread_join(peer, &result) && result == (void *)(uintptr_t)1;
    output[106] = snapshot_errors;
    output[108] = snapshot_valid();
    output[109] = previous >= 8;
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "child")) {
        const char *value = getenv("WASTE_ENV_EXEC"), *child = getenv("WASTE_CHILD");
        return value && !strcmp(value, "child") && child && !strcmp(child, "yes") ? 7 : 9;
    }
    char **initial = environ;
    char copied[] = "before";
    output[0] = setenv("WASTE_COPY", copied, 1);
    copied[0] = '!';
    const char *old = getenv("WASTE_COPY");
    output[1] = old && !strcmp(old, "before");
    output[2] = setenv("WASTE_COPY", "ignored", 0);
    output[3] = !strcmp(getenv("WASTE_COPY"), "before");
    output[4] = setenv("WASTE_COPY", "new=value", -4);
    output[5] = !strcmp(getenv("WASTE_COPY"), "new=value");
    output[6] = setenv("WASTE_EMPTY", "", 1);
    output[7] = getenv("WASTE_EMPTY") && !*getenv("WASTE_EMPTY");
    output[8] = unsetenv("WASTE_EMPTY");
    output[9] = !getenv("WASTE_EMPTY");
    output[10] = unsetenv("WASTE_MISSING");
    output[11] = setenv("", "x", 1); output[12] = errno;
    output[13] = setenv("bad=name", "x", 1); output[14] = errno;
    output[15] = unsetenv(""); output[16] = errno;
    output[17] = unsetenv("bad=name"); output[18] = errno;
    output[19] = !getenv("bad=name");
    output[20] = setenv(NULL, "x", 1); output[21] = errno;
    output[22] = setenv("WASTE_NULL", NULL, 1); output[23] = errno;
    output[24] = !strcmp(secure_getenv("WASTE_COPY"), "new=value") && !strcmp(old, "before");

    char a[] = "DUP=first", b[] = "DUP=second", marker[] = "MARK=kept", malformed[] = "malformed";
    char *borrowed[] = {a, b, marker, malformed, NULL};
    environ = borrowed;
    unsetenv("DUP");
    output[25] = !getenv("DUP") && !strcmp(getenv("MARK"), "kept");
    setenv("OWNED", "copied", 1);
    output[26] = !strcmp(a, "DUP=first") && !strcmp(b, "DUP=second") &&
        !strcmp(marker, "MARK=kept") && !strcmp(getenv("OWNED"), "copied");
    output[30] = environ[1] == malformed;
    environ = initial;
    output[27] = getenv("PATH") != NULL;
    environ = NULL;
    output[28] = setenv("FROM_EMPTY", "yes", 1);
    output[29] = !strcmp(getenv("FROM_EMPTY"), "yes");
    environ = initial;
    errno = 88;
    setenv("WASTE_ENV_SHARED", "left", 1);
    output[31] = errno == 88;
    const char *shared_original = getenv("WASTE_ENV_SHARED");
    void *library = dlopen("/tmp/java-environment.so.wasm", RTLD_NOW);
    void *(*worker)(void *) = library ? (void *(*)(void *))dlsym(library, "java_environment_worker") : NULL;
    output[60] = library != NULL; output[61] = worker != NULL;
    pthread_t threads[4] = {0};
    struct environment_argument arguments[4];
    unsigned created = 0;
    for (unsigned i = 0; i < 4; i++) {
        arguments[i] = (struct environment_argument){&context, i};
        int status = pthread_create(&threads[i], NULL, i < 2 ? environment_probe_worker : worker, &arguments[i]);
        if (status) output[62]++; else created++;
    }
    while (__atomic_load_n(&context.ready, __ATOMIC_ACQUIRE) != created) usleep(1000);
    __atomic_store_n(&context.start, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 4; i++) {
        void *result = NULL;
        if (threads[i] && !pthread_join(threads[i], &result)) output[32 + i * 7 + 6] = (unsigned)(uintptr_t)result;
        for (unsigned at = 0; at < 6; at++) output[32 + i * 7 + at] = context.rows[i][at];
        char name[] = "WASTE_ENV_0"; name[10] = '0' + i;
        const char *value = getenv(name);
        output[64 + i] = value && value[0] == (char)('0' + i) && value[1] == 'c';
    }
    output[63] = library ? dlclose(library) : (unsigned)-1;
    for (char **entry = environ; entry && *entry; entry++)
        if (!strncmp(*entry, "WASTE_ENV_", 10) && (*entry)[10] >= '0' && (*entry)[10] <= '3' && (*entry)[11] == '=') output[68]++;
    output[69] = shared_original && !strcmp(shared_original, "left");
    for (unsigned i = 0; i < 8; i++) setenv("REUSE", i & 1 ? "one" : "two", 1);
    int before = waste_heap_end();
    output[71] = 1;
    for (unsigned i = 0; i < 200; i++) if (setenv("REUSE", i & 1 ? "one" : "two", 1)) output[71] = 0;
    output[70] = waste_heap_end() == before;
    char *missing_argv[] = {"missing", NULL};
    output[72] = execv("/no-such-environment-command", missing_argv); output[73] = errno;
    output[74] = !strcmp(getenv("REUSE"), "one");
    output[75] = getenv("PATH") != NULL;
    setenv("WASTE_FAILURE", "old", 1);
    void *vector_slot = malloc(32);
    unsigned count = 0;
    while (count < 400 && (blocks[count] = malloc(4096))) count++;
    while (count < 512 && (blocks[count] = malloc(1))) count++;
    output[76] = count < 512;
    output[77] = setenv("WASTE_FAILED_NEW", "new", 1); output[78] = errno;
    output[79] = setenv("WASTE_FAILURE", "new", 1); output[80] = errno;
    output[81] = !strcmp(getenv("WASTE_FAILURE"), "old") && !getenv("WASTE_FAILED_NEW");
    output[90] = execv("/no-such-environment-command", missing_argv); output[91] = errno;
    /* One 64-byte block permits the short value node but not its vector.
     * Reallocating it afterwards detects a leaked unpublished node. */
    free(vector_slot);
    output[100] = setenv("VF", "x", 1); output[101] = errno;
    output[102] = !getenv("VF") && !strcmp(getenv("WASTE_FAILURE"), "old");
    vector_slot = malloc(32);
    output[103] = vector_slot != NULL;
    free(vector_slot);
    errno = 88; output[82] = setenv("WASTE_FAILURE", "ignored", 0); output[83] = errno == 88;
    output[84] = unsetenv("WASTE_NOT_PRESENT");
    output[85] = unsetenv("WASTE_FAILURE"); output[86] = !getenv("WASTE_FAILURE");
    while (count) free(blocks[--count]);
    errno = 88;
    output[87] = setenv("WASTE_FAILURE", "recovered", 1);
    output[88] = !strcmp(getenv("WASTE_FAILURE"), "recovered"); output[89] = errno == 88;
    output[92] = !getenv(NULL);
    output[93] = unsetenv(NULL); output[94] = errno;
    output[95] = __builtin_wasm_memory_size(0) <= 16;
    setenv("WASTE_ENV_EXEC", "parent", 1);
    pid_t child = fork();
    if (!child) {
        setenv("WASTE_ENV_EXEC", "child", 1);
        setenv("WASTE_CHILD", "yes", 1);
        char *child_argv[] = {"/usr/bin/java-environment-exec", "child", NULL};
        execv(child_argv[0], child_argv);
        _Exit(99);
    }
    output[96] = child > 0;
    int status = -1;
    output[97] = child > 0 && waitpid(child, &status, 0) == child;
    output[98] = status;
    output[99] = !strcmp(getenv("WASTE_ENV_EXEC"), "parent") && !getenv("WASTE_CHILD");
    snapshot_probe();
    (void)write(1, output, sizeof(output));
    return 0;
}
