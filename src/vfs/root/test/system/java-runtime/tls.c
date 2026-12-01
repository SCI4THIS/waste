/* Inspect actual default, native-TLS and emulated-TLS compiler output. */
_Thread_local unsigned java_probe_tls = 17;
unsigned *java_probe_tls_address(void) { return &java_probe_tls; }
unsigned java_probe_tls_next(void) { return ++java_probe_tls; }
