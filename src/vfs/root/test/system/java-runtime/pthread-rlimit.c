/* Capture actual capability results. WAST owns all expectations. */
#include "pthread-rlimit.h"
#include <fcntl.h>
#include <stdio.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <string.h>
#include <dlfcn.h>
#include <signal.h>
extern void *sbrk(intptr_t);
static struct rlimit_probe context;
static unsigned output[160],used;
static void emit(unsigned value){output[used++]=value;}
static void *empty_stack_worker(void *unused){(void)unused;return NULL;}
static int binary_probe_limit(int resource,int mmap_flags){
    int lo=1,hi=4096,min_ok=0;
    while(lo<=hi){
        int mid=lo+(hi-lo)/2;
        struct rlimit lim={(rlim_t)mid*65536ULL,RLIM_INFINITY};
        if(setrlimit(resource,&lim))return -1;
        void *p=mmap(NULL,65536,PROT_READ|PROT_WRITE,mmap_flags,-1,0);
        if(p!=MAP_FAILED){munmap(p,65536);min_ok=mid;hi=mid-1;}
        else lo=mid+1;
    }
    struct rlimit restore={RLIM_INFINITY,RLIM_INFINITY};
    (void)setrlimit(resource,&restore);
    return min_ok>0?min_ok-1:-1;
}
static int child_mode(const char *mode){
    struct rlimit limit,file_limit;
    if(getrlimit(RLIMIT_NOFILE,&limit))return 99;
    if(getrlimit(RLIMIT_FSIZE,&file_limit)||file_limit.rlim_cur!=4096||
       file_limit.rlim_max!=RLIM_INFINITY)return 98;
    if(!strcmp(mode,"memory-child")){
        struct rlimit core,data,as,rss;
        if(getrlimit(RLIMIT_CORE,&core)||core.rlim_cur!=0||core.rlim_max!=0)return 97;
        if(getrlimit(RLIMIT_DATA,&data)||data.rlim_cur!=268435456ULL||data.rlim_max!=RLIM_INFINITY)return 96;
        if(getrlimit(RLIMIT_AS,&as)||as.rlim_cur!=536870912ULL||as.rlim_max!=RLIM_INFINITY)return 95;
        if(getrlimit(RLIMIT_RSS,&rss)||rss.rlim_cur!=134217728ULL||rss.rlim_max!=RLIM_INFINITY)return 94;
        return 11;
    }
    if(!strcmp(mode,"root-child"))return limit.rlim_cur==0&&limit.rlim_max==12&&getuid()==1000?7:99;
    return limit.rlim_cur==10&&limit.rlim_max==10&&getuid()==1000?9:99;
}
int main(int argc,char **argv){
    if(argc>1)return child_mode(argv[1]);
    struct rlimit limit,canary={0x123456789abcdef0ULL,0xfedcba9876543210ULL};
    struct rlimit fsize_limit;
    errno=77;
    int fsize_query=getrlimit(RLIMIT_FSIZE,&fsize_limit);
    int fsize_default=fsize_query==0&&fsize_limit.rlim_cur==RLIM_INFINITY&&
        fsize_limit.rlim_max==RLIM_INFINITY&&errno==77;
    fsize_limit=(struct rlimit){4096,RLIM_INFINITY};
    int fsize_inheritance_ready=fsize_default&&setrlimit(RLIMIT_FSIZE,&fsize_limit)==0;
    errno=77;emit(getrlimit(RLIMIT_NOFILE,&limit));emit(limit.rlim_cur);emit(limit.rlim_max);
    emit(getdtablesize());emit(sysconf(_SC_OPEN_MAX));emit(errno);
    emit(sizeof(rlim_t));emit((rlim_t)-1>0);emit((unsigned)RLIM_INFINITY);emit((unsigned)(RLIM_INFINITY>>32));
    emit(getrlimit(RLIMIT_NOFILE,NULL));emit(errno);
    emit(setrlimit(RLIMIT_NOFILE,NULL));emit(errno);
    emit(getrlimit(RLIMIT_NOFILE,(struct rlimit *)(uintptr_t)0xfffffff8));emit(errno);
    emit(setrlimit(RLIMIT_NOFILE,(struct rlimit *)(uintptr_t)0xfffffff8));emit(errno);
    emit(getrlimit(99,&canary));emit(errno);
    struct rlimit stack_limit, constrained_stack={65536,RLIM_INFINITY};
    errno=77;emit(getrlimit(RLIMIT_STACK,&stack_limit));emit(errno);
    emit(stack_limit.rlim_cur==RLIM_INFINITY&&stack_limit.rlim_max==RLIM_INFINITY);
    emit(setrlimit(RLIMIT_CPU,NULL));emit(errno);
    limit=(struct rlimit){256,257};emit(setrlimit(RLIMIT_NOFILE,&limit));emit(errno);
    limit=(struct rlimit){64,64};emit(setrlimit(RLIMIT_NOFILE,&limit));emit(errno);
    emit(getrlimit(RLIMIT_NOFILE,&limit)==0&&limit.rlim_cur==64&&limit.rlim_max==64);
    int fd=open("/dev/null",O_RDWR,0);emit(fd>=0);
    emit(dup2(fd,48));limit=(struct rlimit){0,64};emit(setrlimit(RLIMIT_NOFILE,&limit));
    emit(getdtablesize());emit(sysconf(_SC_OPEN_MAX));
    emit(dup(fd));emit(errno);emit(fcntl(fd,F_DUPFD,0));emit(errno);
    emit(dup2(fd,48));emit(errno);emit(dup2(48,48));emit(write(48,"x",1));
    int pipes[2]={91,92};emit(pipe(pipes));emit(errno);emit(pipes[0]==91&&pipes[1]==92);
    emit(open("/tmp/rlimit-missing",O_CREAT|O_RDWR,0600));emit(errno);
    emit(access("/tmp/rlimit-missing",F_OK));emit(errno);
    emit(shm_open("/rlimit-missing",O_CREAT|O_RDWR,0600));emit(errno);
    emit(close(48));emit(close(fd));limit=(struct rlimit){64,64};emit(setrlimit(RLIMIT_NOFILE,&limit));
    emit(shm_open("/rlimit-missing",O_RDONLY,0));emit(errno);
    pid_t child=fork();
    if(!child){
        limit=(struct rlimit){0,12};setrlimit(RLIMIT_NOFILE,&limit);setuid(1000);
        char *args[]={"/usr/bin/java-rlimit-exec","root-child",NULL};execv(args[0],args);_exit(99);
    }
    int status=-1;emit(child>0&&waitpid(child,&status,0)==child);emit(status);
    emit(getrlimit(RLIMIT_NOFILE,&limit)==0&&limit.rlim_cur==64&&limit.rlim_max==64&&getuid()==0);
    void *library=dlopen("/tmp/java-rlimit.so.wasm",RTLD_NOW);
    void *(*worker)(void *)=library?(void *(*)(void *))dlsym(library,"java_rlimit_worker"):NULL;
    emit(library!=NULL);emit(worker!=NULL);
    struct rlimit_argument arguments[4];pthread_t threads[4]={0};unsigned created=0;
    for(unsigned at=0;at<4;at++){
        arguments[at]=(struct rlimit_argument){&context,at};
        int rc=pthread_create(&threads[at],NULL,at<2?rlimit_worker:worker,&arguments[at]);emit(rc);
        if(!rc)created++;
    }
    while(__atomic_load_n(&context.ready,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    __atomic_store_n(&context.start,1,__ATOMIC_RELEASE);
    while(__atomic_load_n(&context.finished,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    limit=(struct rlimit){12,12};emit(setrlimit(RLIMIT_NOFILE,&limit));emit(setuid(1000));
    __atomic_store_n(&context.phase2,1,__ATOMIC_RELEASE);
    for(unsigned at=0;at<4;at++){
        void *result=NULL;emit(threads[at]?pthread_join(threads[at],&result):99);
        context.rows[at][7]=(unsigned)(uintptr_t)result;
        for(unsigned word=0;word<8;word++)emit(context.rows[at][word]);
    }
    emit(library?dlclose(library):99);
    limit=(struct rlimit){12,64};emit(setrlimit(RLIMIT_NOFILE,&limit));emit(errno);
    emit(getrlimit(RLIMIT_NOFILE,&limit)==0&&limit.rlim_cur==12&&limit.rlim_max==12);
    char *bad[]={"/usr/bin/java-rlimit-missing",NULL};emit(execv(bad[0],bad));emit(errno);
    emit(getrlimit(RLIMIT_NOFILE,&limit)==0&&limit.rlim_cur==12&&limit.rlim_max==12);
    child=fork();
    if(!child){
        limit=(struct rlimit){10,10};setrlimit(RLIMIT_NOFILE,&limit);
        char *args[]={"/usr/bin/java-rlimit-exec","inherit",NULL};execv(args[0],args);_exit(99);
    }
    status=-1;emit(child>0&&waitpid(child,&status,0)==child);emit(status);
    emit(getrlimit(RLIMIT_NOFILE,&limit)==0&&limit.rlim_cur==12&&limit.rlim_max==12);
    emit(dup2(1,64));emit(errno);emit(dup2(1,-1));emit(errno);
    emit(setrlimit(RLIMIT_STACK,&constrained_stack)==0);
    pthread_attr_t stack_attr;int stack_attr_ready=pthread_attr_init(&stack_attr)==0;
    emit(stack_attr_ready);
    int stack_attr_size=stack_attr_ready?pthread_attr_setstacksize(&stack_attr,131072):EINVAL;
    emit(stack_attr_size==0);
    pthread_t denied_stack_thread=(pthread_t)0x12345678u;
    pthread_t denied_stack_sentinel=denied_stack_thread;
    int denied_stack_status=stack_attr_size?EINVAL:
        pthread_create(&denied_stack_thread,&stack_attr,empty_stack_worker,NULL);
    emit(denied_stack_status==EAGAIN);
    emit(denied_stack_thread==denied_stack_sentinel);
    if(!denied_stack_status){void *unused=NULL;(void)pthread_join(denied_stack_thread,&unused);}
    emit(setrlimit(RLIMIT_STACK,&stack_limit)==0);
    emit(stack_attr_ready&&pthread_attr_destroy(&stack_attr)==0);
    emit(fsize_inheritance_ready);
    emit(signal(SIGXFSZ,SIG_IGN)!=SIG_ERR);
    int fsize_fd=open("/tmp/java-fsize.bin",O_CREAT|O_TRUNC|O_RDWR,0600);
    fsize_limit=(struct rlimit){32,RLIM_INFINITY};
    emit(fsize_fd>=0&&setrlimit(RLIMIT_FSIZE,&fsize_limit)==0);
    unsigned char fsize_data[40]={0};
    emit(write(fsize_fd,fsize_data,sizeof(fsize_data))==32);
    emit(lseek(fsize_fd,0,SEEK_END)==32);
    errno=0;int beyond_write=write(fsize_fd,fsize_data,1);
    emit(beyond_write==-1&&errno==EFBIG);
    errno=0;int beyond_truncate=ftruncate(fsize_fd,33);
    emit(beyond_truncate==-1&&errno==EFBIG);
    errno=0;int beyond_pwrite=pwrite(fsize_fd,fsize_data,1,32);
    emit(beyond_pwrite==-1&&errno==EFBIG);
    fsize_limit=(struct rlimit){4096,RLIM_INFINITY};
    emit(setrlimit(RLIMIT_FSIZE,&fsize_limit)==0&&close(fsize_fd)==0);

    /* R1/R2 coverage: RLIMIT_CORE, RLIMIT_CPU (ENOSYS), RLIMIT_DATA, RLIMIT_AS, RLIMIT_RSS. */
    struct rlimit core_lim={99,99};
    emit(getrlimit(RLIMIT_CORE,&core_lim)==0&&core_lim.rlim_cur==0&&core_lim.rlim_max==0);
    core_lim=(struct rlimit){0,0};
    emit(setrlimit(RLIMIT_CORE,&core_lim)==0);
    core_lim=(struct rlimit){0,1};errno=0;
    emit(setrlimit(RLIMIT_CORE,&core_lim)==-1&&errno==EPERM);
    core_lim=(struct rlimit){1,0};errno=0;
    emit(setrlimit(RLIMIT_CORE,&core_lim)==-1&&errno==EINVAL);
    struct rlimit cpu_canary={11,22};errno=0;
    emit(getrlimit(RLIMIT_CPU,&cpu_canary)==-1&&errno==ENOSYS&&cpu_canary.rlim_cur==11&&cpu_canary.rlim_max==22);

    struct rlimit data_lim;
    emit(getrlimit(RLIMIT_DATA,&data_lim)==0&&data_lim.rlim_cur==RLIM_INFINITY&&data_lim.rlim_max==RLIM_INFINITY);
    uintptr_t brk0=(uintptr_t)sbrk(0);
    rlim_t lin_bytes=(rlim_t)(unsigned long)__builtin_wasm_memory_size(0)*65536ULL;
    data_lim=(struct rlimit){lin_bytes,RLIM_INFINITY};
    emit(setrlimit(RLIMIT_DATA,&data_lim)==0);
    intptr_t over_data=(intptr_t)(lin_bytes-(rlim_t)brk0)+65536;
    errno=0;
    emit(sbrk(over_data)==(void *)-1&&errno==ENOMEM&&(uintptr_t)sbrk(0)==brk0);
    void *data_bypass_mmap=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    emit(data_bypass_mmap!=MAP_FAILED&&munmap(data_bypass_mmap,65536)==0);
    data_lim=(struct rlimit){RLIM_INFINITY,RLIM_INFINITY};
    emit(setrlimit(RLIMIT_DATA,&data_lim)==0&&sbrk(65536)!=(void *)-1);

    struct rlimit as_lim;
    emit(getrlimit(RLIMIT_AS,&as_lim)==0&&as_lim.rlim_cur==RLIM_INFINITY&&as_lim.rlim_max==RLIM_INFINITY);
    int exact_as=binary_probe_limit(RLIMIT_AS,MAP_PRIVATE|MAP_ANONYMOUS);
    as_lim=(struct rlimit){exact_as>=0?(rlim_t)(exact_as+1)*65536ULL:0,RLIM_INFINITY};
    int as_armed=exact_as>=0&&setrlimit(RLIMIT_AS,&as_lim)==0;
    errno=0;
    void *as_too_big=as_armed?mmap(NULL,131072,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(as_armed&&as_too_big==MAP_FAILED&&errno==ENOMEM);
    void *as_one=as_armed?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(as_one!=MAP_FAILED);
    errno=0;
    void *as_second=as_one!=MAP_FAILED?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(as_one!=MAP_FAILED&&as_second==MAP_FAILED&&errno==ENOMEM);
    void *as_fixed=as_one!=MAP_FAILED?mmap(as_one,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0):MAP_FAILED;
    emit(as_one!=MAP_FAILED&&as_fixed==as_one);
    pthread_t denied_as_thread=(pthread_t)0x23456789u,denied_as_sentinel=denied_as_thread;
    int denied_as_status=as_one!=MAP_FAILED?pthread_create(&denied_as_thread,NULL,empty_stack_worker,NULL):EINVAL;
    emit(denied_as_status==EAGAIN&&denied_as_thread==denied_as_sentinel);
    if(!denied_as_status){void *unused=NULL;(void)pthread_join(denied_as_thread,&unused);}
    int as_unmapped=as_one!=MAP_FAILED&&munmap(as_one,65536)==0;
    void *as_reclaimed=as_unmapped?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(as_reclaimed!=MAP_FAILED&&munmap(as_reclaimed,65536)==0);
    as_lim=(struct rlimit){RLIM_INFINITY,RLIM_INFINITY};
    emit(setrlimit(RLIMIT_AS,&as_lim)==0);

    struct rlimit rss_lim;
    emit(getrlimit(RLIMIT_RSS,&rss_lim)==0&&rss_lim.rlim_cur==RLIM_INFINITY&&rss_lim.rlim_max==RLIM_INFINITY);
    int exact_rss=binary_probe_limit(RLIMIT_RSS,MAP_SHARED|MAP_ANONYMOUS);
    rss_lim=(struct rlimit){exact_rss>=0?(rlim_t)(exact_rss+1)*65536ULL:0,RLIM_INFINITY};
    int rss_armed=exact_rss>=0&&setrlimit(RLIMIT_RSS,&rss_lim)==0;
    void *rss_anon=rss_armed?mmap(NULL,131072,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(rss_anon!=MAP_FAILED&&munmap(rss_anon,131072)==0);
    void *rss_one=rss_armed?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(rss_one!=MAP_FAILED);
    errno=0;
    void *rss_second=rss_one!=MAP_FAILED?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(rss_one!=MAP_FAILED&&rss_second==MAP_FAILED&&errno==ENOMEM);
    int rss_unmapped=rss_one!=MAP_FAILED&&munmap(rss_one,65536)==0;
    void *rss_reclaimed=rss_unmapped?mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0):MAP_FAILED;
    emit(rss_reclaimed!=MAP_FAILED&&munmap(rss_reclaimed,65536)==0);
    rss_lim=(struct rlimit){RLIM_INFINITY,RLIM_INFINITY};
    emit(setrlimit(RLIMIT_RSS,&rss_lim)==0);

    child=fork();
    if(!child){
        struct rlimit dl={268435456ULL,RLIM_INFINITY},al={536870912ULL,RLIM_INFINITY},rl={134217728ULL,RLIM_INFINITY};
        setrlimit(RLIMIT_DATA,&dl);setrlimit(RLIMIT_AS,&al);setrlimit(RLIMIT_RSS,&rl);
        char *args[]={"/usr/bin/java-rlimit-exec","memory-child",NULL};execv(args[0],args);_exit(99);
    }
    status=-1;emit(child>0&&waitpid(child,&status,0)==child&&
        !getrlimit(RLIMIT_DATA,&data_lim)&&data_lim.rlim_cur==RLIM_INFINITY&&
        !getrlimit(RLIMIT_AS,&as_lim)&&as_lim.rlim_cur==RLIM_INFINITY&&
        !getrlimit(RLIMIT_RSS,&rss_lim)&&rss_lim.rlim_cur==RLIM_INFINITY);
    emit(status);
    (void)write(1,output,used*sizeof(*output));return 0;
}
