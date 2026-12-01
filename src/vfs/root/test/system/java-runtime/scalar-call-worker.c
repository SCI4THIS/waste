#include "scalar-call-probe.h"
extern "C" int java_scalar_block(uint32_t *words,uint32_t callback) {
    if(callback==1)pthread_exit((void *)77);
    if(callback==2)return fork();
    __atomic_add_fetch(words+2,1,__ATOMIC_RELAXED);
    scalar_ready(words);scalar_wait(words+1);
    usleep(1000);
    int result=((int (*)(int,long long))(uintptr_t)callback)(5,INT64_C(0x100000002));
    usleep(1000);
    return result+10;
}
