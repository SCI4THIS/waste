/* Actual PIC data and functions for the public default/named lookup probe. */
int lookup_data = 37;
int lookup_add(int value) { return value + lookup_data; }
int root_marker(void) { return 99; }

__attribute__((visibility("hidden"))) int lookup_hidden = 123;
#ifdef WASTE_SHARED_MEMORY_V1
_Thread_local int lookup_tls = 9;
#endif
