/* Observations only; expected results belong to pthread-signals-runtime.wast. */
#include "pthread-signals.h"
#include <dlfcn.h>
#include <string.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static sem_t info_ready;
static unsigned info_cleanup_calls, info_returned, info_mode;
static int info_status, info_errno;
static siginfo_t info_observed;
static void info_cleanup(void *unused) { (void)unused; info_cleanup_calls++; }
static void *info_worker(void *unused) {
    (void)unused;
    sigset_t set; sigemptyset(&set); sigaddset(&set,SIGUSR1);
    struct timespec timeout={2,0};
    pthread_cleanup_push(info_cleanup,NULL);
    sem_post(&info_ready);
    info_status=info_mode ? sigtimedwait(&set,&info_observed,&timeout) : sigwaitinfo(&set,&info_observed);
    info_errno=errno; info_returned++;
    pthread_cleanup_pop(0);
    return (void *)61;
}
static unsigned output[512], used, counts[4][2], cpu_done;
static _Thread_local unsigned identity;
static void emit(unsigned value) { output[used++]=value; }
static void info_acceptance(void) {
    sigset_t set,old; sigemptyset(&set); sigaddset(&set,SIGUSR1);
    emit(pthread_sigmask(SIG_BLOCK,&set,&old));
    siginfo_t info; memset(&info,0x5a,sizeof(info));
    struct timespec zero={0,0}, invalid={0,1000000000}, short_wait={0,2000000};
    errno=73; emit(sigtimedwait(&set,&info,&zero)); emit(errno); emit(info.si_signo==0x5a5a5a5a);
    emit(sigtimedwait(&set,&info,&invalid)); emit(errno);
    emit(raise(SIGUSR1));
    emit(sigwaitinfo(&set,(siginfo_t *)(uintptr_t)(UINT32_MAX-63))); emit(errno);
    sigset_t pending; sigpending(&pending); emit(sigismember(&pending,SIGUSR1));
    errno=73; emit(sigwaitinfo(&set,&info)); emit(info.si_signo); emit(info.si_errno);
    emit(info.si_code==SI_TKILL); emit(info.si_pid==getpid()); emit(info.si_uid==getuid());
    unsigned reserved=0; for(unsigned i=0;i<26;i++)reserved|=(unsigned)info.si_reserved[i];
    emit(reserved); emit(errno);
    emit(kill(getpid(),SIGUSR1)); errno=74; emit(sigtimedwait(&set,NULL,&zero)); emit(errno);
    emit(sigtimedwait(&set,&info,&short_wait)); emit(errno);
    for(unsigned mode=0;mode<6;mode++) {
        info_mode=mode&1; info_returned=info_cleanup_calls=0; info_status=info_errno=0;
        pthread_t thread; void *result=NULL;
        emit(sem_init(&info_ready,0,0)); emit(pthread_create(&thread,NULL,info_worker,NULL));
        while(sem_wait(&info_ready))if(errno!=EINTR)_exit(88);
        usleep(2000);
        emit(mode<2 ? pthread_cancel(thread) : pthread_kill(thread,mode<4 ? SIGUSR1 : SIGUSR2));
        emit(pthread_join(thread,&result));
        emit(mode<2 ? result==PTHREAD_CANCELED : result==(void *)61);
        emit(info_cleanup_calls); emit(info_returned);
        if(mode>=2) {
            emit(info_status);
            if(mode<4) { emit(info_observed.si_code==SI_TKILL); emit(info_observed.si_pid==getpid()); }
            else emit(info_errno);
        }
        emit(sem_destroy(&info_ready));
    }
    emit(pthread_sigmask(SIG_SETMASK,&old,NULL));
}
static void caught(int signal) {
    int saved=errno;
    __atomic_add_fetch(&counts[identity][signal==SIGUSR2],1,__ATOMIC_RELAXED);
    if(identity==3)__atomic_store_n(&cpu_done,1,__ATOMIC_RELEASE);
    errno=saved;
}
static void wait_sem(sem_t *sem) {
    while(sem_wait(sem))if(errno!=EINTR)_exit(90);
}
static void checkpoint(signal_probe *probe) {
    if(sem_post(&probe->ready))_exit(91);
    wait_sem(&probe->go);
}
static unsigned member(int signal) {
    sigset_t set;
    if(sigpending(&set))_exit(92);
    return sigismember(&set,signal);
}
static void *run(void *pointer) {
    signal_probe *probe=pointer;unsigned *row=probe->rows,id=probe->id;
    identity=id;errno=80+(int)id;
    sigset_t current,one;
    sigemptyset(&one);sigaddset(&one,SIGUSR1);
    if(probe->mode){
        row[0]=pthread_sigmask(SIG_UNBLOCK,&one,NULL);
        if(sem_post(&probe->ready))_exit(93);
        while(!__atomic_load_n(&cpu_done,__ATOMIC_ACQUIRE))__asm__ volatile("" ::: "memory");
        row[1]=counts[id][0];row[2]=errno;
        return (void *)1;
    }
    row[0]=pthread_sigmask(99,NULL,&current);
    row[1]=sigismember(&current,SIGUSR1);row[2]=sigismember(&current,SIGUSR2);
    checkpoint(probe);
    row[3]=member(SIGUSR1);row[4]=member(SIGUSR2);
    checkpoint(probe);
    row[5]=id==2?pthread_sigmask(SIG_UNBLOCK,&one,NULL):0;
    row[6]=counts[id][0];row[7]=member(SIGUSR1);
    checkpoint(probe);
    row[8]=id==1?pthread_sigmask(SIG_UNBLOCK,&one,NULL):0;
    row[9]=counts[id][0];row[10]=member(SIGUSR1);
    checkpoint(probe);
    sigemptyset(&one);sigaddset(&one,SIGUSR2);
    row[11]=id==2?pthread_sigmask(SIG_UNBLOCK,&one,NULL):0;
    row[12]=counts[id][1];
    checkpoint(probe);
    sigemptyset(&one);sigaddset(&one,SIGUSR1);
    if(pthread_sigmask(SIG_BLOCK,&one,NULL))_exit(94);
    sigemptyset(&current);sigaddset(&current,SIGUSR2);
    if(pthread_sigmask(SIG_UNBLOCK,&current,NULL))_exit(95);
    if(sem_post(&probe->ready))_exit(96);
    int signal=0;
    row[13]=sigwait(&one,&signal);row[14]=signal;row[15]=errno;
    row[16]=counts[id][0];row[17]=counts[id][1];
    __atomic_store_n(&probe->done,1,__ATOMIC_RELEASE);
    checkpoint(probe);
    if(id==1){row[18]=sigwait(&one,&signal);row[19]=signal;row[20]=member(SIGUSR1);}
    checkpoint(probe);
    row[21]=raise(SIGUSR1);row[22]=member(SIGUSR1);
    row[23]=sigwait(&one,&signal);row[24]=signal;row[25]=errno;row[26]=pthread_equal(pthread_self(),probe->tid);
    return (void *)(uintptr_t)errno;
}
static void *fatal_worker(void *pointer) {
    signal_probe *probe=pointer;
    sigset_t set;sigemptyset(&set);sigaddset(&set,(int)probe->mode);
    if(pthread_sigmask(SIG_UNBLOCK,&set,NULL) || sem_post(&probe->ready))_exit(98);
    for(;;)usleep(1000);
}
static void release(signal_probe *probe) {
    if(sem_post(&probe->go))_exit(97);
    wait_sem(&probe->ready);
}
static void prepare(signal_probe *probe,unsigned id,void *(*entry)(void *)) {
    *probe=(signal_probe){0};probe->id=id;probe->entry=entry;
    emit(sem_init(&probe->ready,0,0));emit(sem_init(&probe->go,0,0));
}
int main(int argc,char **argv) {
    if(argc>2 && !strcmp(argv[1],"exec-pending")){
        unsigned row[12];int signal=0;sigset_t set;
        row[0]=member(SIGUSR1);row[1]=member(SIGUSR2);
        row[2]=pthread_sigmask(99,NULL,&set);row[3]=sigismember(&set,SIGUSR1);row[4]=sigismember(&set,SIGUSR2);
        row[5]=sigwait(&set,&signal);row[6]=signal;row[7]=sigwait(&set,&signal);row[8]=signal;
        row[9]=member(SIGUSR1)|member(SIGUSR2);
        row[10]=pthread_kill((pthread_t)strtoull(argv[2],NULL,10),0);
        unsigned remaining=alarm(0);row[11]=remaining>0 && remaining<=100000;
        return write(1,row,sizeof(row))==(ssize_t)sizeof(row)?0:9;
    }
    if(argc>1 && !strcmp(argv[1],"park")){
        sigset_t set;sigemptyset(&set);sigaddset(&set,SIGUSR1);
        if(pthread_sigmask(SIG_BLOCK,&set,NULL))return 5;
        if(write(1,"SIGW",4)!=4)return 6;
        int signal=0;return sigwait(&set,&signal)?7:8;
    }
    struct sigaction action={0};action.sa_handler=caught;action.sa_flags=SA_RESTART;
    emit(sigaction(SIGUSR1,&action,NULL));emit(sigaction(SIGUSR2,&action,NULL));
    sigset_t both,old;
    sigemptyset(&both);sigaddset(&both,SIGUSR1);sigaddset(&both,SIGUSR2);
    errno=73;emit(pthread_sigmask(SIG_BLOCK,&both,&old));emit(errno);
    sigset_t previous=both;
    emit(pthread_sigmask(SIG_SETMASK,&previous,&previous));emit(sigismember(&previous,SIGUSR1));emit(sigismember(&previous,SIGUSR2));
    emit(pthread_sigmask(99,&both,NULL));emit(errno);
    emit(pthread_sigmask(SIG_BLOCK,(const sigset_t *)(uintptr_t)(UINT32_MAX-3),NULL));
    emit(pthread_sigmask(SIG_UNBLOCK,&both,(sigset_t *)(uintptr_t)(UINT32_MAX-3)));
    emit(pthread_sigmask(99,NULL,&previous));emit(sigismember(&previous,SIGUSR1));emit(sigismember(&previous,SIGUSR2));
    sigset_t fatal;sigemptyset(&fatal);sigaddset(&fatal,SIGKILL);sigaddset(&fatal,SIGSTOP);
    emit(pthread_sigmask(SIG_BLOCK,&fatal,NULL));emit(pthread_sigmask(99,NULL,&previous));
    emit(sigismember(&previous,SIGKILL));emit(sigismember(&previous,SIGSTOP));
    emit(pthread_kill(pthread_self(),0));emit(pthread_kill(UINT64_MAX,0));emit(pthread_kill(pthread_self(),129));emit(errno);
    int untouched=123;
    emit(sigwait(NULL,&untouched));emit(untouched);
    emit(sigwait(&both,(int *)(uintptr_t)(UINT32_MAX-3)));emit(errno);
    void *library=dlopen("/tmp/java-signals.so.wasm",RTLD_NOW);
    void *(*foreign)(void *)=library?(void *(*)(void *))dlsym(library,"java_signal_worker"):NULL;
    emit(library!=NULL);emit(foreign!=NULL);if(!foreign)return 3;
    signal_probe probes[2];prepare(&probes[0],1,run);prepare(&probes[1],2,run);
    emit(pthread_create(&probes[0].tid,NULL,run,&probes[0]));
    emit(pthread_create(&probes[1].tid,NULL,foreign,&probes[1]));
    for(unsigned i=0;i<2;i++)wait_sem(&probes[i].ready);
    emit(pthread_kill(probes[0].tid,SIGUSR1));emit(member(SIGUSR1));
    emit(kill(getpid(),SIGUSR2));
    for(unsigned phase=0;phase<5;phase++)for(unsigned i=0;i<2;i++)release(&probes[i]);
    emit(pthread_kill(probes[0].tid,SIGUSR2));
    while(!__atomic_load_n(&counts[1][1],__ATOMIC_ACQUIRE))usleep(1000);
    emit(pthread_kill(probes[0].tid,SIGUSR1));wait_sem(&probes[0].ready);
    emit(__atomic_load_n(&probes[1].done,__ATOMIC_ACQUIRE));
    emit(kill(getpid(),SIGUSR1));wait_sem(&probes[1].ready);
    for(unsigned i=0;i<3;i++)emit(pthread_kill(probes[0].tid,SIGUSR1));
    for(unsigned i=0;i<2;i++)release(&probes[i]);
    for(unsigned i=0;i<2;i++){
        emit(sem_post(&probes[i].go));void *result=NULL;
        emit(pthread_join(probes[i].tid,&result));emit((uintptr_t)result);
        for(unsigned j=0;j<27;j++)emit(probes[i].rows[j]);
        emit(pthread_kill(probes[i].tid,0));emit(sem_destroy(&probes[i].ready));emit(sem_destroy(&probes[i].go));
    }
    signal_probe cpu;prepare(&cpu,3,run);cpu.mode=1;
    emit(pthread_create(&cpu.tid,NULL,foreign,&cpu));wait_sem(&cpu.ready);
    emit(pthread_kill(cpu.tid,SIGUSR1));void *result=NULL;
    emit(pthread_join(cpu.tid,&result));emit((uintptr_t)result);
    for(unsigned i=0;i<3;i++)emit(cpu.rows[i]);
    emit(sem_destroy(&cpu.ready));emit(sem_destroy(&cpu.go));
    emit(pthread_kill(pthread_self(),SIGUSR1));emit(kill(getpid(),SIGUSR2));
    int pipefd[2];emit(pipe(pipefd));pid_t child=fork();
    if(!child){
        unsigned row[8];int signal=0;
        row[0]=member(SIGUSR1);row[1]=member(SIGUSR2);
        row[2]=pthread_sigmask(99,NULL,&previous);row[3]=sigismember(&previous,SIGUSR1);row[4]=sigismember(&previous,SIGUSR2);
        row[5]=pthread_kill(probes[0].tid,0);row[6]=pthread_kill(pthread_self(),SIGUSR1);row[7]=sigwait(&both,&signal)==0 && signal==SIGUSR1;
        _exit(write(pipefd[1],row,sizeof(row))==(ssize_t)sizeof(row)?0:4);
    }
    int writer_close=close(pipefd[1]);
    int status=-1;emit(waitpid(child,&status,0)==child);emit(status);
    unsigned row[8]={0};emit(read(pipefd[0],row,sizeof(row)));for(unsigned i=0;i<8;i++)emit(row[i]);
    emit(close(pipefd[0]));emit(writer_close);
    int signal=0;emit(sigwait(&both,&signal));emit(signal);emit(sigwait(&both,&signal));emit(signal);
    emit(counts[0][0]);emit(counts[0][1]);emit(dlclose(library));
    for(unsigned i=0;i<2;i++){
        int fatal_signal=i?SIGKILL:SIGTERM;child=fork();
        if(!child){
            signal_probe target={0};target.mode=(unsigned)fatal_signal;
            sigfillset(&fatal);
            if(pthread_sigmask(SIG_BLOCK,&fatal,NULL) || sem_init(&target.ready,0,0) ||
               pthread_create(&target.tid,NULL,fatal_worker,&target))_exit(10);
            wait_sem(&target.ready);
            if(pthread_kill(target.tid,fatal_signal))_exit(11);
            for(;;)usleep(1000);
        }
        emit(waitpid(child,&status,0)==child);emit(WIFSIGNALED(status));emit(WTERMSIG(status));
    }
    emit(pipe(pipefd));child=fork();
    if(!child){
        signal_probe peer={0};peer.id=1;
        if(sem_init(&peer.ready,0,0) || sem_init(&peer.go,0,0) || pthread_create(&peer.tid,NULL,run,&peer))_exit(12);
        wait_sem(&peer.ready);
        if(pthread_kill(peer.tid,SIGUSR1) || pthread_kill(pthread_self(),SIGUSR2) || kill(getpid(),SIGUSR1))_exit(13);
        alarm(100000);
        char tid[32];snprintf(tid,sizeof(tid),"%llu",(unsigned long long)peer.tid);
        if(dup2(pipefd[1],1)<0)_exit(14);
        char *arguments[]={"/tmp/java-signals.wasm","exec-pending",tid,NULL};
        execv(arguments[0],arguments);_exit(15);
    }
    writer_close=close(pipefd[1]);
    emit(waitpid(child,&status,0)==child);emit(status);
    unsigned exec_row[12]={0};emit(read(pipefd[0],exec_row,sizeof(exec_row)));
    for(unsigned i=0;i<12;i++)emit(exec_row[i]);
    emit(close(pipefd[0]));emit(writer_close);
    emit(pthread_sigmask(SIG_SETMASK,&old,NULL));
    errno=79;emit(pthread_kill(pthread_self(),SIGUSR1));emit(counts[0][0]);emit(errno);
    emit(raise(SIGUSR2));emit(counts[0][1]);emit(errno);
    info_acceptance();
    return write(1,output,used*sizeof(*output))==(ssize_t)(used*sizeof(*output))?0:1;
}
