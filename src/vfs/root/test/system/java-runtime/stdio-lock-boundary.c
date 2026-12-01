#include <stdio.h>
/* Compile only: legacy must not advertise shared-v1 stream locking. */
int java_stdio_boundary(FILE *file) { return ftrylockfile(file); }
