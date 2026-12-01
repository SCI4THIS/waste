/* Separate unsupported module: eager validation must reject its call before
 * execution can write beyond the bounded interpreter argument frame. */
#include <stdint.h>
#include "scalar-oversized-max.h"
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int32_t values[258];
    for (unsigned i=0;i<258;i++) values[i]=(int32_t)i;
    return scalar_typed_oversized(values);
}
