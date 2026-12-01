static _Thread_local volatile unsigned value = 37;
__attribute__((visibility("default")))
unsigned dso_tls_next(void) { return ++value; }
