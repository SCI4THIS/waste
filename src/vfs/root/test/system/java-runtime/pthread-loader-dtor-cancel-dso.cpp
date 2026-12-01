#include <fcntl.h>
#include <unistd.h>

extern "C" void __wasm_call_dtors(void) {
    const char ready_path[] = "/tmp/java-loader-dtor-cancel.ready";
    int descriptor = open(ready_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return;
    (void)write(descriptor, "1", 1);
    (void)close(descriptor);
    (void)pause();
}
