# Guest inputs only; installed.wast owns all result assertions.
/usr/bin/clang --version > /tmp/clang-version.txt
printf 'int main( {\n' > /tmp/clang-invalid.c
/usr/bin/clang --target=wasm32-unknown-unknown -fsyntax-only \
  /tmp/clang-invalid.c > /tmp/clang-invalid-output.txt 2>&1
printf '%s\n' "$?" > /tmp/clang-invalid-status.txt
cat > /tmp/clang-valid.c <<'CLANG_INPUT'
#pragma clang __debug sleep
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
static int close_library(void *handle) {
    if (dlclose(handle))
        return 53;
    if (dlsym(handle, "probe_next") || !dlerror())
        return 54;
    return 0;
}
static int check_libraries(void) {
    typedef int (*counter)(void);
    void *previous_c = NULL, *previous_cxx = NULL;
    for (int cycle = 0; cycle < 2; ++cycle) {
        void *c = dlopen("/tmp/clang-c.so.wasm", RTLD_NOW);
        void *cxx = dlopen("/tmp/clang-cxx.so.wasm", RTLD_NOW);
        if (!c || !cxx || c == previous_c || cxx == previous_cxx)
            return 51;
        counter c_next = (counter)dlsym(c, "probe_next");
        counter cxx_next = (counter)dlsym(cxx, "probe_next");
        if (!c_next || c_next() != 7 || c_next() != 8 ||
            !cxx_next || cxx_next() != 17 || cxx_next() != 18)
            return 52;
        int result = close_library(c);
        if (result)
            return result;
        if (cxx_next() != 19)
            return 55;
        result = close_library(cxx);
        if (result)
            return result;
        previous_c = c;
        previous_cxx = cxx;
    }
    return 0;
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "check-dso"))
        return check_libraries();
    char text[32];
    memcpy(text, "guest-clang", sizeof "guest-clang");
    printf("%s:%zu\n", text, strlen(text));
    printf("%s|%s|%s\n", __TIMESTAMP__, __DATE__, __TIME__);
    return 37;
}
CLANG_INPUT
SOURCE_DATE_EPOCH=946684800 /usr/bin/clang /tmp/clang-valid.c -o /tmp/clang-valid.wasm > /tmp/clang-compile-output.txt 2>&1
printf '%s\n' "$?" > /tmp/clang-compile-status.txt
/bin/wasm /tmp/clang-valid.wasm > /tmp/clang-run-output.txt 2>&1
printf '%s\n' "$?" > /tmp/clang-run-status.txt

cat > /tmp/clang-c-dso.c <<'CLANG_INPUT'
#include <stdio.h>
static int count;
static const char *volatile open_marker = "c-open";
__attribute__((constructor)) static void start(void) {
    count = 7;
    puts(open_marker);
}
__attribute__((destructor)) static void finish(void) {
    printf("c-close:%d\n", count);
}
int probe_next(void) {
    return count++;
}
CLANG_INPUT
cat > /tmp/clang-cxx-dso.cpp <<'CLANG_INPUT'
#include <stdio.h>
struct Probe {
    int count;
    Probe() : count(17) { puts("cxx-open"); }
    ~Probe() { printf("cxx-close:%d\n", count); }
};
static Probe probe;
extern "C" int probe_next(void) {
    return probe.count++;
}
CLANG_INPUT
{
    /usr/bin/clang -c /tmp/clang-c-dso.c -o /tmp/clang-c-dso.o &&
        /usr/bin/clang -shared -Wl,--export=probe_next /tmp/clang-c-dso.o -o /tmp/clang-c.so.wasm
} > /tmp/clang-dso-build.txt 2>&1
clang_c_status=$?
/usr/bin/clang -fno-exceptions -Wl,--shared,--export=probe_next /tmp/clang-cxx-dso.cpp -o /tmp/clang-cxx.so.wasm >> /tmp/clang-dso-build.txt 2>&1
clang_cxx_status=$?
/bin/wasm /tmp/clang-valid.wasm check-dso > /tmp/clang-dso-output.txt 2>&1
printf '%s:%s:%s\n' "$clang_c_status" "$clang_cxx_status" "$?" > /tmp/clang-dso-status.txt
printf 'parent-alive\n' > /tmp/clang-parent.txt
