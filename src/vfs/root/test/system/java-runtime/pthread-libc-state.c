/* Observations only; WAST owns expected calendar values and thread results. */
#include "pthread-libc-state.h"
#include <limits.h>
#include <fcntl.h>
extern int32_t waste_heap_end(void);
static struct libc_state_probe context;
static unsigned output[128];
static void *blocks[512];
static int distinct(const uintptr_t *pointers) {
    for (unsigned i = 0; i < 4; i++) {
        if (!pointers[i]) return 0;
        for (unsigned j = 0; j < i; j++) if (pointers[i] == pointers[j]) return 0;
    }
    return 1;
}
static int unchanged(const void *pointer, size_t size) {
    const unsigned char *bytes = (const unsigned char *)pointer;
    for (size_t i = 0; i < size; i++) if (bytes[i] != 0x5a) return 0;
    return 1;
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "entropy")) { (void)arc4random(); return 0; }
    int initial_random = rand(); srand(1);
    int default_seed = rand() == initial_random;
    time_t epoch = 0, negative = -1, leap = 951782400LL, century = -2203891200LL;
    struct tm date;
    gmtime_r(&epoch, &date);
    output[0] = date.tm_year; output[1] = date.tm_mon; output[2] = date.tm_mday;
    output[3] = date.tm_wday; output[4] = date.tm_yday;
    localtime_r(&negative, &date);
    output[5] = date.tm_sec; output[6] = date.tm_min; output[7] = date.tm_hour;
    output[8] = date.tm_mday; output[9] = date.tm_mon; output[10] = date.tm_year;
    output[11] = date.tm_yday; output[12] = date.tm_wday;
    gmtime_r(&leap, &date);
    output[13] = date.tm_mday; output[14] = date.tm_mon; output[15] = date.tm_year;
    output[16] = date.tm_wday; output[17] = date.tm_yday;
    gmtime_r(&century, &date);
    output[18] = date.tm_mday; output[19] = date.tm_year; output[20] = date.tm_yday; output[21] = date.tm_wday;
    date = (struct tm){.tm_sec = -1, .tm_min = 61, .tm_hour = -1, .tm_mday = 30, .tm_mon = 13, .tm_year = 123};
    output[22] = (unsigned)mktime(&date);
    output[23] = date.tm_sec; output[24] = date.tm_min; output[25] = date.tm_hour;
    output[26] = date.tm_mday; output[27] = date.tm_mon; output[28] = date.tm_year;
    output[29] = date.tm_wday; output[30] = date.tm_yday;
    gmtime_r(&negative, &date); errno = 88;
    output[31] = (unsigned)mktime(&date); output[32] = errno;
    time_t far = 946684800LL + 500 * 12622780800LL;
    struct tm *held = gmtime(&epoch);
    output[35] = gmtime_r(&far, &date) == &date;
    output[33] = date.tm_year; output[34] = date.tm_wday;
    output[36] = held && held->tm_year == 70 && held->tm_mday == 1;
    output[37] = !strcmp(textdomain(NULL), "messages");
    char domain[] = "retained";
    const char *retained = textdomain(domain); domain[0] = '!';
    output[38] = !strcmp(nl_langinfo(CODESET), "UTF-8");
    const struct lconv *locale = localeconv();
    output[39] = locale->int_frac_digits == 127 && locale->frac_digits == 127 &&
        locale->p_cs_precedes == 127 && locale->p_sep_by_space == 127 && locale->n_cs_precedes == 127 &&
        locale->n_sep_by_space == 127 && locale->p_sign_posn == 127 && locale->n_sign_posn == 127;
    context.library = dlopen("/tmp/java-libc-state.so.wasm", RTLD_NOW);
    void *(*worker)(void *) = context.library ? (void *(*)(void *))dlsym(context.library, "java_libc_state_worker") : NULL;
    output[88] = context.library != NULL; output[89] = worker != NULL;
    pthread_t threads[4] = {0}; struct libc_state_argument arguments[4];
    srand(12345);
    for (unsigned i = 0; i < 4; i++) {
        arguments[i] = (struct libc_state_argument){&context, i};
        if (pthread_create(&threads[i], NULL, i < 2 ? libc_state_worker : worker, &arguments[i])) output[90]++;
    }
    if (output[90]) { (void)write(1, output, sizeof(output)); return 0; }
    while (__atomic_load_n(&context.ready, __ATOMIC_ACQUIRE) != 4) usleep(1000);
    __atomic_store_n(&context.start, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 4; i++) {
        void *result = NULL;
        if (!pthread_join(threads[i], &result)) output[40 + i * 12 + 11] = (unsigned)(uintptr_t)result;
        for (unsigned at = 0; at < 11; at++) output[40 + i * 12 + at] = context.rows[i][at];
    }
    output[91] = dlclose(context.library);
    output[92] = distinct(context.time_pointers); output[93] = distinct(context.error_pointers);
    output[94] = distinct(context.cursor_pointers); output[95] = 1;
    output[100] = output[101] = 1;
    for (unsigned i = 0; i < 4; i++) {
        if (!context.domains[i] || context.domains[i][7] != (char)('0' + i)) output[95] = 0;
        for (unsigned j = 0; j < 32; j++) {
            unsigned index = i * 32 + j;
            output[96] ^= context.draws[i][j]; output[97] += context.draws[i][j]; output[99]++;
            const char *path = context.paths[i][j];
            for (unsigned previous = 0; previous < index; previous++)
                if (!strcmp(path, context.paths[previous / 32][previous % 32])) output[100] = 0;
            int fd = open(path, O_RDONLY); unsigned marker = 0;
            if (fd < 0 || read(fd, &marker, 4) != 4 || marker != ((i + 1) << 16 | j)) output[101] = 0;
            if (fd >= 0) close(fd);
            if (unlink(path)) output[102]++;
        }
    }
    output[98] = rand();
    int before = waste_heap_end();
    for (unsigned i = 0; i < 200; i++) textdomain(i & 1 ? "worker-0" : "worker-1");
    output[103] = waste_heap_end() == before; output[104] = retained && !strcmp(retained, "retained");
    before = waste_heap_end();
    for (unsigned i = 0; i < 200; i++) { (void)setlocale(LC_ALL, ""); (void)nl_langinfo(ABMON_1); (void)localeconv(); }
    output[105] = waste_heap_end() == before;
    output[106] = !setlocale(LC_ALL, "no-such-locale");
    output[107] = !setlocale(-1, "C"); output[108] = errno;
    const char *selected = textdomain(NULL);
    unsigned count = 0;
    while (count < 400 && (blocks[count] = malloc(4096))) count++;
    while (count < 512 && (blocks[count] = malloc(1))) count++;
    output[109] = count < 512; output[110] = !textdomain("unpublished"); output[111] = errno;
    output[112] = textdomain(NULL) == selected;
    output[113] = !strcmp(setlocale(LC_ALL, NULL), "C.UTF-8") && !strcmp(localeconv()->decimal_point, ".");
    output[114] = gmtime_r(&epoch, &date) == &date && date.tm_year == 70;
    while (count) free(blocks[--count]);
    errno = 88; output[115] = !strcmp(textdomain("recovered"), "recovered"); output[116] = errno;
    unsigned char entropy[257]; output[117] = getentropy(entropy, sizeof(entropy)); output[118] = errno;
    errno = 88; for (unsigned i = 0; i < 16; i++) (void)arc4random();
    output[119] = errno == 88 && default_seed && !strcmp(strerror(INT_MIN), "errno -2147483648");
    (void)dlerror(); output[120] = !dlerror(); output[121] = dlclose(NULL); output[122] = errno;
    output[123] = dlerror() != NULL && !dlerror();
    time_t maximum = LLONG_MAX, minimum = LLONG_MIN;
    memset(&date, 0x5a, sizeof(date));
    output[124] = !gmtime_r(&maximum, &date) && unchanged(&date, sizeof(date)); output[125] = errno;
    output[126] = !gmtime_r(&minimum, &date) && unchanged(&date, sizeof(date)); output[127] = errno;
    struct tm boundary = {.tm_year = INT_MAX, .tm_mon = 12, .tm_mday = 1};
    struct tm saved = boundary;
    output[124] &= mktime(&boundary) == -1 && errno == EOVERFLOW && !memcmp(&boundary, &saved, sizeof(boundary));
    boundary = (struct tm){.tm_year = INT_MIN, .tm_mon = -1, .tm_mday = 1}; saved = boundary;
    output[126] &= mktime(&boundary) == -1 && errno == EOVERFLOW && !memcmp(&boundary, &saved, sizeof(boundary));
    (void)write(1, output, sizeof(output));
    return 0;
}
