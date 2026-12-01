extern int atexit(void (*)(void));
static void callback(void) {}
__attribute__((visibility("default")))
int register_empty_callback(void) { return atexit(callback); }
