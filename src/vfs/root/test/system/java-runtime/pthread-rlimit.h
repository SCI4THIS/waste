#ifndef JAVA_RLIMIT_PROBE_H
#define JAVA_RLIMIT_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/resource.h>
#include <errno.h>
struct rlimit_probe {unsigned ready,start,finished,phase2,rows[4][8];};
struct rlimit_argument {struct rlimit_probe *probe;unsigned index;};
static void *rlimit_worker(void *pointer){
    struct rlimit_argument *arg=(struct rlimit_argument *)pointer;
    unsigned id=arg->index,*row=arg->probe->rows[id];
    __atomic_add_fetch(&arg->probe->ready,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->start,__ATOMIC_ACQUIRE))usleep(1000);
    for(unsigned round=0;round<32;round++){
        struct rlimit limit={(round+id)&1?16u:24u,(round+id)&1?32u:40u},observed;
        errno=80+id;
        row[0]+=setrlimit(RLIMIT_NOFILE,&limit)==0;
        int rc=getrlimit(RLIMIT_NOFILE,&observed);
        row[1]+=!rc&&((observed.rlim_cur==16&&observed.rlim_max==32)||
                     (observed.rlim_cur==24&&observed.rlim_max==40));
        int descriptors=getdtablesize();row[2]+=descriptors==16||descriptors==24;
        long configured=sysconf(_SC_OPEN_MAX);row[3]+=configured==16||configured==24;
        usleep(1000);
    }
    row[4]=errno;
    __atomic_add_fetch(&arg->probe->finished,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->phase2,__ATOMIC_ACQUIRE))usleep(1000);
    for(unsigned round=0;round<16;round++){
        struct rlimit observed,raise={8,16},invalid={13,12};
        row[5]+=getrlimit(RLIMIT_NOFILE,&observed)==0&&observed.rlim_cur==12&&observed.rlim_max==12;
        int denied=setrlimit(RLIMIT_NOFILE,&raise)==-1&&errno==EPERM;
        denied=denied&&setrlimit(RLIMIT_NOFILE,&invalid)==-1&&errno==EINVAL;
        row[6]+=denied;usleep(1000);
    }
    return(void *)(uintptr_t)(900+id);
}
#endif
