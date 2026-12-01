#include "pthread-stdio.h"
extern "C" void *java_stdio_worker(void *argument) { return stdio_probe_worker(argument); }
extern "C" void *java_stdio_reader(void *argument) { return stdio_probe_reader(argument); }
