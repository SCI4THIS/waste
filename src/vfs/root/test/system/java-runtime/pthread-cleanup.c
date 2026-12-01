#include "pthread-cleanup.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <sys/mman.h>
#include <time.h>
#include <termios.h>
#include <sys/uio.h>
#include <sys/socket.h>
static uint32_t output[160];
static unsigned count, noops;
static pthread_key_t key;
static cleanup_stats stats[2];
static cleanup_payload payload[2];
static void *(*start)(void *);
static void (*handler)(void *);
static void record(int value) { output[count++]=(uint32_t)value; }
static void key_destructor(void *pointer) {
    cleanup_payload *data=pointer;
    cleanup_stats *s=data->stats;
    s->sequence=s->sequence*10+9;
    s->key_cleared += pthread_getspecific(key)==0;
    s->key_calls++;
    if (data->child) {
        uint32_t report[]={s->sequence,s->calls,s->stack_ok,s->tls_dtors};
        if (write(data->write_fd,report,sizeof(report))!=sizeof(report)) _exit(101);
    }
    cleanup_notify(&data->done);
}
static void report(cleanup_stats *s) {
    record(s->sequence); record(s->calls); record(s->stack_ok); record(s->errno_ok);
    record(s->tls_ok); record(s->tls_dtors); record(s->key_calls); record(s->key_cleared);
    record(s->transition_ok); record(s->evaluations);
}
static void reset(unsigned i,unsigned mode) {
    stats[i]=(cleanup_stats){0};
    payload[i]=(cleanup_payload){&stats[i],&key,0,0,0,0,mode,0,-1,-1};
}
static void noop(void *unused) { (void)unused; noops++; }
static void many(unsigned depth) {
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    pthread_cleanup_push(noop,0);
    if (depth) many(depth-1);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
}
static volatile uint32_t cancel_ready;
static pthread_mutex_t cancel_mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cancel_condition=PTHREAD_COND_INITIALIZER;
static unsigned cancel_cleanup_calls;
static volatile uint32_t clockwait_cancel_ready;
static pthread_mutex_t clockwait_cancel_mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t clockwait_cancel_condition=PTHREAD_COND_INITIALIZER;
static unsigned clockwait_cancel_cleanup_calls, clockwait_cancel_returned;
static volatile uint32_t select_cancel_ready;
static unsigned select_cancel_cleanup_calls, select_cancel_returned;
static volatile uint32_t read_cancel_ready;
static unsigned read_cancel_cleanup_calls, read_cancel_returned;
static volatile uint32_t write_cancel_ready;
static unsigned write_cancel_cleanup_calls, write_cancel_returned;
static unsigned vector_cancel_mode;
static unsigned char full_pipe[4096];
static volatile uint32_t lock_cancel_ready;
static unsigned lock_cancel_cleanup_calls, lock_cancel_returned;
static volatile uint32_t sigwait_cancel_ready;
static unsigned sigwait_cancel_cleanup_calls, sigwait_cancel_returned;
static volatile uint32_t waitpid_cancel_ready;
static unsigned waitpid_cancel_cleanup_calls, waitpid_cancel_returned;
static unsigned waitpid_cancel_errno;
static pid_t waitpid_cancel_child;
static unsigned waitpid_cancel_use_waitid;
static volatile uint32_t positional_cancel_ready, positional_cancel_go;
static int positional_cancel_fd;
static unsigned positional_cancel_mode, positional_cancel_cleanup_calls;
static unsigned positional_cancel_returned;
static unsigned msync_cancel_cleanup_calls, msync_cancel_returned;
static unsigned msync_cancel_request_error;
static unsigned cancellation_point_mode;
static unsigned clock_nanosleep_contract_ok;
static volatile uint32_t nanosleep_alarm_calls;
static volatile uint32_t stdio_cancel_ready;
static FILE *stdio_cancel_stream;
static unsigned stdio_cancel_cleanup_calls, stdio_cancel_returned;
static unsigned stdio_cancel_mode;
static volatile uint32_t stdio_buffered_ready, stdio_buffered_go;
static unsigned stdio_buffered_returned;
static unsigned stdio_buffered_mode;
static unsigned stdio_point_mode, stdio_point_returned;
static volatile uint32_t stdio_point_ready, stdio_point_go;
static volatile uint32_t sleep_cancel_ready;
static unsigned sleep_cancel_cleanup_calls, sleep_cancel_returned;
static void stdio_cancel_cleanup(void *unused) {
    (void)unused;
    stdio_cancel_cleanup_calls++;
}
static void *stdio_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(stdio_cancel_cleanup,0);
    __atomic_store_n(&stdio_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&stdio_cancel_ready,1);
    if (stdio_cancel_mode) (void)fwrite("x",1,1,stdio_cancel_stream);
    else (void)fgetc(stdio_cancel_stream);
    stdio_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void *stdio_buffered_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(stdio_cancel_cleanup,0);
    __atomic_store_n(&stdio_buffered_ready,1,__ATOMIC_RELEASE);
    waste_wake_word(&stdio_buffered_ready,1);
    while (!__atomic_load_n(&stdio_buffered_go,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_buffered_go,0,WASTE_WAIT_CLOCK_NONE,0);
    if (stdio_buffered_mode) {
        if (stdio_buffered_mode == 1) {
            unsigned char byte;
            (void)fread(&byte,1,1,stdio_cancel_stream);
        } else {
            char line[8];
            (void)fgets(line,sizeof(line),stdio_cancel_stream);
        }
    } else {
        (void)fgetc(stdio_cancel_stream);
    }
    stdio_buffered_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void *stdio_point_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(stdio_cancel_cleanup,0);
    __atomic_store_n(&stdio_point_ready,1,__ATOMIC_RELEASE);
    waste_wake_word(&stdio_point_ready,1);
    while (!__atomic_load_n(&stdio_point_go,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_point_go,0,WASTE_WAIT_CLOCK_NONE,0);
    if (stdio_point_mode == 0) (void)fseek(stdio_cancel_stream,0,SEEK_SET);
    else if (stdio_point_mode == 1) (void)ftell(stdio_cancel_stream);
    else if (stdio_point_mode == 2) (void)fflush(stdio_cancel_stream);
    else (void)fclose(stdio_cancel_stream);
    stdio_point_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void sleep_cancel_cleanup(void *unused) {
    (void)unused;
    sleep_cancel_cleanup_calls++;
}
static void *sleep_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(sleep_cancel_cleanup,0);
    __atomic_store_n(&sleep_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&sleep_cancel_ready,1);
    sleep(10);
    sleep_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void positional_cancel_cleanup(void *unused) {
    (void)unused;
    positional_cancel_cleanup_calls++;
}
static void msync_cancel_cleanup(void *unused) {
    (void)unused;
    msync_cancel_cleanup_calls++;
}
static void nanosleep_alarm_handler(int signal_number) {
    (void)signal_number;
    nanosleep_alarm_calls++;
}
static void *msync_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(msync_cancel_cleanup,0);
    msync_cancel_request_error = pthread_cancel(pthread_self()) != 0;
    if (cancellation_point_mode == 0)
        (void)msync((void *)(uintptr_t)1,1,MS_SYNC);
    else if (cancellation_point_mode == 1)
        (void)clock_nanosleep(CLOCK_MONOTONIC,0,&(struct timespec){1,0},0);
    else if (cancellation_point_mode == 2)
        (void)connect(-1,0,0);
    else if (cancellation_point_mode == 3)
        (void)accept(-1,0,0);
    else if (cancellation_point_mode == 4)
        (void)send(-1,0,0,0);
    else if (cancellation_point_mode == 5)
        (void)recv(-1,0,0,0);
    else if (cancellation_point_mode == 6)
        (void)sendto(-1,0,0,0,0,0);
    else if (cancellation_point_mode == 7)
        (void)recvfrom(-1,0,0,0,0,0);
    else if (cancellation_point_mode == 8)
        (void)sendmsg(-1,0,0);
    else if (cancellation_point_mode == 9)
        (void)recvmsg(-1,0,0);
    else if (cancellation_point_mode == 10)
        (void)pause();
    else {
        sigset_t mask;
        sigemptyset(&mask);
        (void)sigsuspend(&mask);
    }
    msync_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void *positional_cancel_worker(void *unused) {
    (void)unused;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,0);
    pthread_cleanup_push(positional_cancel_cleanup,0);
    __atomic_store_n(&positional_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&positional_cancel_ready,1);
    while (!__atomic_load_n(&positional_cancel_go,__ATOMIC_ACQUIRE))
        waste_wait_word(&positional_cancel_go,0,WASTE_WAIT_CLOCK_NONE,0);
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE,0);
    unsigned char byte=0x5a;
    switch (positional_cancel_mode) {
      case 0: pread(positional_cancel_fd,&byte,1,0); break;
      case 1: pwrite(positional_cancel_fd,&byte,1,0); break;
      case 2: fsync(positional_cancel_fd); break;
      case 3: fdatasync(positional_cancel_fd); break;
      case 4: (void)open("/tmp/java-cleanup-positional",O_RDONLY); break;
      case 5: close(positional_cancel_fd); break;
      case 6: (void)openat(AT_FDCWD,"/tmp/java-cleanup-positional",O_RDONLY); break;
      case 7: (void)creat("/tmp/java-cleanup-creat",0600); break;
      default: tcdrain(1); break;
    }
    positional_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void waitpid_cancel_cleanup(void *unused) {
    (void)unused;
    waitpid_cancel_cleanup_calls++;
    waitpid_cancel_errno += errno == ECANCELED;
}
static void *waitpid_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(waitpid_cancel_cleanup,0);
    __atomic_store_n(&waitpid_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&waitpid_cancel_ready,1);
    if (waitpid_cancel_use_waitid) {
        siginfo_t info;
        (void)waitid(P_PID,(id_t)waitpid_cancel_child,&info,WEXITED|WNOWAIT);
    } else {
        int status=0;
        (void)waitpid(waitpid_cancel_child,&status,0);
    }
    waitpid_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void sigwait_cancel_cleanup(void *unused) {
    (void)unused;
    sigwait_cancel_cleanup_calls++;
}
static void *sigwait_cancel_worker(void *unused) {
    (void)unused;
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set,SIGUSR1);
    pthread_sigmask(SIG_BLOCK,&set,0);
    pthread_cleanup_push(sigwait_cancel_cleanup,0);
    __atomic_store_n(&sigwait_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&sigwait_cancel_ready,1);
    int signal=0;
    sigwait(&set,&signal);
    sigwait_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void cancel_cleanup(void *unused) {
    (void)unused;
    cancel_cleanup_calls += pthread_mutex_unlock(&cancel_mutex)==0;
}
static void *cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(cancel_cleanup,0);
    pthread_mutex_lock(&cancel_mutex);
    __atomic_store_n(&cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&cancel_ready,1);
    pthread_cond_wait(&cancel_condition,&cancel_mutex);
    pthread_mutex_unlock(&cancel_mutex);
    pthread_cleanup_pop(0);
    return 0;
}
static void clockwait_cancel_cleanup(void *unused) {
    (void)unused;
    clockwait_cancel_cleanup_calls += pthread_mutex_unlock(&clockwait_cancel_mutex)==0;
}
static void *clockwait_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(clockwait_cancel_cleanup,0);
    pthread_mutex_lock(&clockwait_cancel_mutex);
    __atomic_store_n(&clockwait_cancel_ready,1,__ATOMIC_RELEASE);
    waste_wake_word(&clockwait_cancel_ready,1);
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC,&deadline);
    deadline.tv_sec += 3600;
    (void)pthread_cond_clockwait(&clockwait_cancel_condition,
        &clockwait_cancel_mutex,CLOCK_MONOTONIC,&deadline);
    clockwait_cancel_returned++;
    pthread_mutex_unlock(&clockwait_cancel_mutex);
    pthread_cleanup_pop(0);
    return 0;
}
static void select_cancel_cleanup(void *unused) {
    (void)unused;
    select_cancel_cleanup_calls += errno == ECANCELED;
}
static void *select_cancel_worker(void *unused) {
    (void)unused;
    pthread_cleanup_push(select_cancel_cleanup,0);
    __atomic_store_n(&select_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&select_cancel_ready,1);
    struct timespec timeout={10,0};
    pselect(0,0,0,0,&timeout,0);
    select_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void read_cancel_cleanup(void *unused) {
    (void)unused;
    read_cancel_cleanup_calls++;
}
static void *read_cancel_worker(void *descriptor) {
    pthread_cleanup_push(read_cancel_cleanup,0);
    __atomic_store_n(&read_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&read_cancel_ready,1);
    unsigned char byte;
    if (vector_cancel_mode==1) {
        struct iovec vector={&byte,1};
        readv((int)(intptr_t)descriptor,&vector,1);
    } else read((int)(intptr_t)descriptor,&byte,1);
    read_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void write_cancel_cleanup(void *unused) {
    (void)unused;
    write_cancel_cleanup_calls++;
}
static void *write_cancel_worker(void *descriptor) {
    pthread_cleanup_push(write_cancel_cleanup,0);
    __atomic_store_n(&write_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&write_cancel_ready,1);
    unsigned char byte=0x5a;
    if (vector_cancel_mode==2) {
        struct iovec vector={&byte,1};
        writev((int)(intptr_t)descriptor,&vector,1);
    } else write((int)(intptr_t)descriptor,&byte,1);
    write_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static void lock_cancel_cleanup(void *unused) {
    (void)unused;
    lock_cancel_cleanup_calls++;
}
static void *lock_cancel_worker(void *descriptor) {
    pthread_cleanup_push(lock_cancel_cleanup,0);
    __atomic_store_n(&lock_cancel_ready,1,__ATOMIC_RELEASE); waste_wake_word(&lock_cancel_ready,1);
    lockf((int)(intptr_t)descriptor,F_LOCK,1);
    lock_cancel_returned++;
    pthread_cleanup_pop(0);
    return 0;
}
static int lock_cancellation_probe(void) {
    static const char path[]="/tmp/java-cleanup-cancel-lock";
    int fd=open(path,O_CREAT|O_RDWR,0600),ready_pipe[2],release_pipe[2];
    if(fd<0||pipe(ready_pipe)||pipe(release_pipe))return 1;
    pid_t holder=fork();
    if(holder<0)return 2;
    if(!holder){
        close(ready_pipe[0]);close(release_pipe[1]);
        struct flock lock={F_WRLCK,SEEK_SET,0,1,0};
        int status=fcntl(fd,F_SETLK,&lock);
        unsigned char byte=status?0:1;
        write(ready_pipe[1],&byte,1);
        if(!status)read(release_pipe[0],&byte,1);
        _exit(status?3:0);
    }
    close(ready_pipe[1]);close(release_pipe[0]);
    unsigned char ready=0;
    if(read(ready_pipe[0],&ready,1)!=1||ready!=1)return 3;
    errno=0;
    int test_status=lockf(fd,F_TEST,1),test_errno=errno;
    errno=0;
    int try_status=lockf(fd,F_TLOCK,1),try_errno=errno;
    if(test_status!=-1||test_errno!=EACCES||try_status!=-1||
       (try_errno!=EACCES&&try_errno!=EAGAIN))return 9;
    pthread_t thread;void *result=0;
    if(pthread_create(&thread,0,lock_cancel_worker,(void *)(intptr_t)fd))return 4;
    while(!__atomic_load_n(&lock_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&lock_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if(pthread_cancel(thread)||pthread_join(thread,&result))return 5;
    unsigned char release=1;
    if(write(release_pipe[1],&release,1)!=1)return 6;
    int status=-1;
    if(waitpid(holder,&status,0)!=holder||status)return 7;
    if(lockf(fd,F_LOCK,1)||lockf(fd,F_ULOCK,1))return 10;
    close(ready_pipe[0]);close(release_pipe[1]);close(fd);unlink(path);
    return result==PTHREAD_CANCELED&&lock_cancel_cleanup_calls==1&&
        lock_cancel_returned==0?0:8;
}
static int cancellation_probe(void) {
    pthread_t thread; void *result=0;
    if (pthread_create(&thread,0,cancel_worker,0)) return 1;
    while (!__atomic_load_n(&cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 2;
    uint32_t report[64]={(uint32_t)(uintptr_t)result,cancel_cleanup_calls,
        pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED,0),pthread_setcancelstate(PTHREAD_CANCEL_ENABLE,0)};
    if (pthread_create(&thread,0,select_cancel_worker,0)) return 4;
    while (!__atomic_load_n(&select_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&select_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 5;
    report[4]=(uint32_t)(uintptr_t)result== (uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[5]=select_cancel_cleanup_calls;
    report[6]=select_cancel_returned;
    int descriptors[2];
    if (pipe(descriptors)) return 7;
    if (pthread_create(&thread,0,read_cancel_worker,(void *)(intptr_t)descriptors[0])) return 8;
    while (!__atomic_load_n(&read_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&read_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 9;
    report[7]=(uint32_t)(uintptr_t)result== (uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[8]=read_cancel_cleanup_calls;
    report[9]=read_cancel_returned;
    close(descriptors[0]); close(descriptors[1]);
    vector_cancel_mode=1; read_cancel_ready=0; read_cancel_cleanup_calls=0; read_cancel_returned=0;
    if (pipe(descriptors)) return 47;
    if (pthread_create(&thread,0,read_cancel_worker,(void *)(intptr_t)descriptors[0])) return 48;
    while (!__atomic_load_n(&read_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&read_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 49;
    report[55]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[56]=read_cancel_cleanup_calls;
    report[57]=read_cancel_returned;
    close(descriptors[0]); close(descriptors[1]); vector_cancel_mode=0;
    if (pipe(descriptors)) return 10;
    if (write(descriptors[1],full_pipe,sizeof(full_pipe))!=(ssize_t)sizeof(full_pipe)) return 11;
    if (pthread_create(&thread,0,write_cancel_worker,(void *)(intptr_t)descriptors[1])) return 12;
    while (!__atomic_load_n(&write_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&write_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 13;
    report[10]=(uint32_t)(uintptr_t)result== (uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[11]=write_cancel_cleanup_calls;
    report[12]=write_cancel_returned;
    close(descriptors[0]); close(descriptors[1]);
    if (pipe(descriptors)) return 50;
    if (write(descriptors[1],full_pipe,sizeof(full_pipe))!=(ssize_t)sizeof(full_pipe)) return 51;
    vector_cancel_mode=2; write_cancel_ready=0; write_cancel_cleanup_calls=0; write_cancel_returned=0;
    if (pthread_create(&thread,0,write_cancel_worker,(void *)(intptr_t)descriptors[1])) return 52;
    while (!__atomic_load_n(&write_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&write_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 53;
    report[58]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[59]=write_cancel_cleanup_calls;
    report[60]=write_cancel_returned;
    close(descriptors[0]); close(descriptors[1]); vector_cancel_mode=0;
    int lock_status=lock_cancellation_probe();
    report[13]=lock_status==0;
    report[14]=lock_cancel_cleanup_calls;
    report[15]=lock_cancel_returned;
    if (pthread_create(&thread,0,sigwait_cancel_worker,0)) return 14;
    while (!__atomic_load_n(&sigwait_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&sigwait_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 15;
    report[16]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[17]=sigwait_cancel_cleanup_calls;
    report[18]=sigwait_cancel_returned;
    int gate[2];
    if (pipe(gate)) return 16;
    waitpid_cancel_child=fork();
    if (waitpid_cancel_child<0) return 17;
    if (!waitpid_cancel_child) {
        close(gate[1]); unsigned char byte=0;
        if (read(gate[0],&byte,1)!=1) _exit(1);
        _exit(0);
    }
    close(gate[0]);
    if (pthread_create(&thread,0,waitpid_cancel_worker,0)) return 18;
    while (!__atomic_load_n(&waitpid_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&waitpid_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread) || pthread_join(thread,&result)) return 19;
    report[19]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[20]=waitpid_cancel_cleanup_calls;
    report[21]=waitpid_cancel_returned;
    report[22]=waitpid_cancel_errno;
    unsigned char gate_release=1;
    if (write(gate[1],&gate_release,1)!=1) return 20;
    close(gate[1]);
    int child_status=-1;
    if (waitpid(waitpid_cancel_child,&child_status,0)!=waitpid_cancel_child||child_status) return 21;
    if (pipe(gate)) return 27;
    waitpid_cancel_child=fork();
    if (waitpid_cancel_child<0) return 28;
    if (!waitpid_cancel_child) {
        close(gate[1]); unsigned char byte=0;
        if (read(gate[0],&byte,1)!=1) _exit(1);
        _exit(0);
    }
    close(gate[0]);
    waitpid_cancel_use_waitid=1;
    waitpid_cancel_ready=0; waitpid_cancel_cleanup_calls=0;
    waitpid_cancel_returned=0; waitpid_cancel_errno=0;
    if (pthread_create(&thread,0,waitpid_cancel_worker,0)) return 29;
    while (!__atomic_load_n(&waitpid_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&waitpid_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 30;
    report[35]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[36]=waitpid_cancel_cleanup_calls;
    report[37]=waitpid_cancel_returned;
    gate_release=1;
    if (write(gate[1],&gate_release,1)!=1) return 31;
    close(gate[1]);
    child_status=-1;
    if (waitpid(waitpid_cancel_child,&child_status,0)!=waitpid_cancel_child||child_status) return 32;
    msync_cancel_cleanup_calls=msync_cancel_returned=msync_cancel_request_error=0;
    cancellation_point_mode=0;
    if (pthread_create(&thread,0,msync_cancel_worker,0)) return 62;
    if (pthread_join(thread,&result)) return 63;
    unsigned first_cancelled=(uint32_t)(uintptr_t)result==
        (uint32_t)(uintptr_t)PTHREAD_CANCELED;
    cancellation_point_mode=1;
    if (pthread_create(&thread,0,msync_cancel_worker,0)) return 64;
    if (pthread_join(thread,&result)) return 65;
    report[38]=!msync_cancel_request_error && first_cancelled &&
        (uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[39]=msync_cancel_cleanup_calls;
    report[40]=msync_cancel_returned;
    int saved_errno=errno;
    errno=EDOM;
    struct timespec zero={0,0}, invalid_nsec={0,1000000000}, past={-1,0};
    clock_nanosleep_contract_ok=
        clock_nanosleep(-1,0,&zero,0)==EINVAL && errno==EDOM &&
        clock_nanosleep(CLOCK_MONOTONIC,2,&zero,0)==EINVAL && errno==EDOM &&
        clock_nanosleep(CLOCK_MONOTONIC,0,&invalid_nsec,0)==EINVAL && errno==EDOM &&
        clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&past,0)==0 && errno==EDOM &&
        clock_nanosleep(CLOCK_MONOTONIC,0,&zero,0)==0 && errno==EDOM;
    struct timespec deadline, after;
    int future_ok=clock_gettime(CLOCK_MONOTONIC,&deadline)==0;
    if(future_ok){
        deadline.tv_nsec+=2000000;
        if(deadline.tv_nsec>=1000000000){deadline.tv_sec++;deadline.tv_nsec-=1000000000;}
        future_ok=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&deadline,0)==0&&errno==EDOM;
    }
    future_ok=future_ok&&clock_gettime(CLOCK_MONOTONIC,&after)==0&&
        (after.tv_sec>deadline.tv_sec||
         (after.tv_sec==deadline.tv_sec&&after.tv_nsec>=deadline.tv_nsec));
    clock_nanosleep_contract_ok &= future_ok;
    struct sigaction alarm_action={0}, previous_alarm_action;
    alarm_action.sa_handler=nanosleep_alarm_handler;
    sigemptyset(&alarm_action.sa_mask);
    nanosleep_alarm_calls=0;
    if(sigaction(SIGALRM,&alarm_action,&previous_alarm_action)) return 66;
    struct timespec long_sleep={2,0}, remaining_sleep={0,0};
    alarm(1);
    int sleep_status=nanosleep(&long_sleep,&remaining_sleep);
    int sleep_errno=errno;
    alarm(0);
    uint64_t remaining_ns=(uint64_t)remaining_sleep.tv_sec*1000000000u+
        (uint32_t)remaining_sleep.tv_nsec;
    clock_nanosleep_contract_ok &= sleep_status==-1&&sleep_errno==EINTR&&
        nanosleep_alarm_calls==1&&remaining_ns>0&&remaining_ns<2000000000u;
    nanosleep_alarm_calls=0;
    errno=0;
    alarm(1);
    int pause_status=pause();
    int pause_errno=errno;
    alarm(0);
    clock_nanosleep_contract_ok &= pause_status==-1&&pause_errno==EINTR&&
        nanosleep_alarm_calls==1;
    sigset_t suspend_mask;
    sigemptyset(&suspend_mask);
    nanosleep_alarm_calls=0;
    alarm(1);
    int suspend_status=sigsuspend(&suspend_mask);
    int suspend_errno=errno;
    alarm(0);
    clock_nanosleep_contract_ok &= suspend_status==-1&&suspend_errno==EINTR&&
        nanosleep_alarm_calls==1;
    if(sigaction(SIGALRM,&previous_alarm_action,0)) return 67;
    errno=saved_errno;
    report[38] &= clock_nanosleep_contract_ok;
    report[61]=report[62]=report[63]=0;
    for (unsigned mode=2;mode<=11;mode++) {
        cancellation_point_mode=mode;
        if (pthread_create(&thread,0,msync_cancel_worker,0)) return 68;
        if (pthread_join(thread,&result)) return 69;
        if ((uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED) {
            report[61] |= 1u << (mode-2);
            report[62]++;
        }
    }
    report[63]=msync_cancel_returned;
    positional_cancel_fd=open("/tmp/java-cleanup-positional",O_CREAT|O_RDWR|O_TRUNC,0600);
    if (positional_cancel_fd<0||write(positional_cancel_fd,"x",1)!=1) return 22;
    for (unsigned mode=0;mode<6;mode++) {
        positional_cancel_mode=mode;
        positional_cancel_ready=0; positional_cancel_go=0;
        positional_cancel_cleanup_calls=0; positional_cancel_returned=0;
        if (pthread_create(&thread,0,positional_cancel_worker,0)) return 23;
        while (!__atomic_load_n(&positional_cancel_ready,__ATOMIC_ACQUIRE))
            waste_wait_word(&positional_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
        if (pthread_cancel(thread)) return 24;
        __atomic_store_n(&positional_cancel_go,1,__ATOMIC_RELEASE); waste_wake_word(&positional_cancel_go,1);
        if (pthread_join(thread,&result)) return 25;
        unsigned at=23+mode*3;
        report[at]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
        report[at+1]=positional_cancel_cleanup_calls;
        report[at+2]=positional_cancel_returned;
    }
    if (fcntl(positional_cancel_fd,F_GETFD)<0) return 26;
    close(positional_cancel_fd); unlink("/tmp/java-cleanup-positional");
    int stdio_pipe[2];
    if (pipe(stdio_pipe)) return 33;
    stdio_cancel_stream=fdopen(stdio_pipe[0],"r");
    if (!stdio_cancel_stream) return 34;
    stdio_cancel_ready=0; stdio_cancel_cleanup_calls=0; stdio_cancel_returned=0;
    if (pthread_create(&thread,0,stdio_cancel_worker,0)) return 35;
    while (!__atomic_load_n(&stdio_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 36;
    report[41]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[42]=stdio_cancel_cleanup_calls;
    report[43]=stdio_cancel_returned;
    int stream_lock=ftrylockfile(stdio_cancel_stream);
    report[44]=stream_lock==0;
    if (!stream_lock) funlockfile(stdio_cancel_stream);
    fclose(stdio_cancel_stream); close(stdio_pipe[1]);
    if (pipe(stdio_pipe)) return 37;
    if (write(stdio_pipe[1],full_pipe,sizeof(full_pipe))!=(ssize_t)sizeof(full_pipe)) return 38;
    stdio_cancel_stream=fdopen(stdio_pipe[1],"w");
    if (!stdio_cancel_stream) return 39;
    stdio_cancel_mode=1; stdio_cancel_ready=0;
    stdio_cancel_cleanup_calls=0; stdio_cancel_returned=0;
    if (pthread_create(&thread,0,stdio_cancel_worker,0)) return 40;
    while (!__atomic_load_n(&stdio_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 41;
    report[45]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[46]=stdio_cancel_cleanup_calls;
    report[47]=stdio_cancel_returned;
    stream_lock=ftrylockfile(stdio_cancel_stream);
    report[48]=stream_lock==0;
    if (!stream_lock) funlockfile(stdio_cancel_stream);
    fclose(stdio_cancel_stream); close(stdio_pipe[0]);
    sleep_cancel_ready=0; sleep_cancel_cleanup_calls=0; sleep_cancel_returned=0;
    if (pthread_create(&thread,0,sleep_cancel_worker,0)) return 42;
    while (!__atomic_load_n(&sleep_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&sleep_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)||pthread_join(thread,&result)) return 43;
    report[49]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[50]=sleep_cancel_cleanup_calls;
    report[51]=sleep_cancel_returned;
    positional_cancel_mode=6; positional_cancel_ready=0; positional_cancel_go=0;
    positional_cancel_cleanup_calls=0; positional_cancel_returned=0;
    if (pthread_create(&thread,0,positional_cancel_worker,0)) return 44;
    while (!__atomic_load_n(&positional_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&positional_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)) return 45;
    __atomic_store_n(&positional_cancel_go,1,__ATOMIC_RELEASE); waste_wake_word(&positional_cancel_go,1);
    if (pthread_join(thread,&result)) return 46;
    report[52]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    report[53]=positional_cancel_cleanup_calls;
    report[54]=positional_cancel_returned;
    return write(1,report,sizeof(report))==(ssize_t)sizeof(report) ? 0 : 6;
}
static int clockwait_cancellation_probe(void) {
    pthread_t thread; void *result=0;
    clockwait_cancel_ready=clockwait_cancel_cleanup_calls=clockwait_cancel_returned=0;
    if(pthread_create(&thread,0,clockwait_cancel_worker,0))return 1;
    while(!__atomic_load_n(&clockwait_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&clockwait_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    /* Acquiring this mutex proves the worker released it inside the wait. */
    if(pthread_mutex_lock(&clockwait_cancel_mutex))return 2;
    if(pthread_cancel(thread)){pthread_mutex_unlock(&clockwait_cancel_mutex);return 3;}
    if(pthread_mutex_unlock(&clockwait_cancel_mutex))return 4;
    if(pthread_join(thread,&result))return 5;
    uint32_t report[]={(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED,
        clockwait_cancel_cleanup_calls,clockwait_cancel_returned};
    if(write(1,report,sizeof(report))!=(ssize_t)sizeof(report))return 6;
    return report[0]&&report[1]==1&&report[2]==0?0:7;
}
static int buffered_stdio_cancel_once(unsigned mode, uint32_t outcome[4]) {
    int descriptors[2];
    pthread_t thread;
    void *result=0;
    if (pipe(descriptors) || write(descriptors[1],"a\nbc",4)!=4) return 1;
    stdio_cancel_stream=fdopen(descriptors[0],"r");
    if (!stdio_cancel_stream || fgetc(stdio_cancel_stream)!='a') return 2;
    stdio_buffered_mode=mode;
    stdio_cancel_cleanup_calls=stdio_buffered_returned=0;
    stdio_buffered_ready=stdio_buffered_go=0;
    if (pthread_create(&thread,0,stdio_buffered_cancel_worker,0)) return 3;
    while (!__atomic_load_n(&stdio_buffered_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_buffered_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)) return 4;
    __atomic_store_n(&stdio_buffered_go,1,__ATOMIC_RELEASE);
    waste_wake_word(&stdio_buffered_go,1);
    if (pthread_join(thread,&result)) return 5;
    int stream_lock=ftrylockfile(stdio_cancel_stream);
    if (!stream_lock) funlockfile(stdio_cancel_stream);
    outcome[0]=
        (uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    outcome[1]=stdio_cancel_cleanup_calls;
    outcome[2]=stdio_buffered_returned;
    outcome[3]=stream_lock==0;
    fclose(stdio_cancel_stream); close(descriptors[1]);
    return 0;
}
static int stdio_point_cancel_once(unsigned mode, uint32_t outcome[4]) {
    static const char path[]="/tmp/java-cleanup-stream-point";
    int descriptor=open(path,O_CREAT|O_TRUNC|O_RDWR,0600);
    if (descriptor<0) return 1;
    if (write(descriptor,"x",1)!=1 || lseek(descriptor,0,SEEK_SET)<0) {
        close(descriptor); unlink(path); return 2;
    }
    stdio_cancel_stream=fdopen(descriptor,"r+");
    if (!stdio_cancel_stream) { close(descriptor); unlink(path); return 3; }
    stdio_point_mode=mode; stdio_point_ready=stdio_point_go=0;
    stdio_point_returned=stdio_cancel_cleanup_calls=0;
    pthread_t thread; void *result=0;
    if (pthread_create(&thread,0,stdio_point_cancel_worker,0)) return 4;
    while (!__atomic_load_n(&stdio_point_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&stdio_point_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)) return 5;
    __atomic_store_n(&stdio_point_go,1,__ATOMIC_RELEASE);
    waste_wake_word(&stdio_point_go,1);
    if (pthread_join(thread,&result)) return 6;
    int stream_lock=ftrylockfile(stdio_cancel_stream);
    if (!stream_lock) funlockfile(stdio_cancel_stream);
    outcome[0]=(uint32_t)(uintptr_t)result==(uint32_t)(uintptr_t)PTHREAD_CANCELED;
    outcome[1]=stdio_cancel_cleanup_calls;
    outcome[2]=stdio_point_returned;
    outcome[3]=stream_lock==0;
    if (!fclose(stdio_cancel_stream)) stdio_cancel_stream=NULL;
    unlink(path);
    return 0;
}
static int buffered_stdio_cancellation_probe(void) {
    uint32_t outcome[12];
    if (buffered_stdio_cancel_once(0,outcome) ||
        buffered_stdio_cancel_once(1,outcome+4) ||
        buffered_stdio_cancel_once(2,outcome+8)) return 6;
    int output=open("/tmp/java-cleanup-buffered.bin",O_CREAT|O_TRUNC|O_WRONLY,0600);
    int saved=output<0 ? errno : 0;
    if (output>=0 && write(output,outcome,sizeof(outcome))!=(ssize_t)sizeof(outcome)) saved=errno;
    if (output>=0) close(output);
    return saved ? 7 : 0;
}
static int stdio_point_cancellation_probe(void) {
    uint32_t outcome[16];
    for (unsigned mode=0;mode<4;mode++)
        if (stdio_point_cancel_once(mode,outcome+mode*4)) return 1;
    return write(1,outcome,sizeof(outcome))==(ssize_t)sizeof(outcome) ? 0 : 2;
}
static int creat_cancel_probe(void) {
    pthread_t thread; void *result=0;
    positional_cancel_mode=7; positional_cancel_ready=0; positional_cancel_go=0;
    positional_cancel_cleanup_calls=0; positional_cancel_returned=0;
    if (pthread_create(&thread,0,positional_cancel_worker,0)) return 1;
    while (!__atomic_load_n(&positional_cancel_ready,__ATOMIC_ACQUIRE))
        waste_wait_word(&positional_cancel_ready,0,WASTE_WAIT_CLOCK_NONE,0);
    if (pthread_cancel(thread)) return 2;
    __atomic_store_n(&positional_cancel_go,1,__ATOMIC_RELEASE); waste_wake_word(&positional_cancel_go,1);
    if (pthread_join(thread,&result)) return 3;
    uint32_t outcome[]={(uint32_t)(uintptr_t)result==
        (uint32_t)(uintptr_t)PTHREAD_CANCELED,
        positional_cancel_cleanup_calls,positional_cancel_returned};
    return write(1,outcome,sizeof(outcome))==(ssize_t)sizeof(outcome) ? 0 : 4;
}
static void *loader_cancel_open(void *unused) {
    (void)unused;
    return dlopen("/tmp/java-loader-cancel.so.wasm", RTLD_NOW);
}
static int loader_cancel_probe(void) {
    pthread_t owner;
    void *owner_result=0;
    const char ready_path[]="/tmp/java-loader-cancel.ready";
    (void)unlink(ready_path);
    if (pthread_create(&owner,0,loader_cancel_open,0)) return 1;
    int ready=-1;
    for (unsigned attempt=0;attempt<10000;attempt++) {
        ready=open(ready_path,O_RDONLY);
        if (ready>=0) break;
        if (errno!=ENOENT) break;
        usleep(1000);
    }
    if (ready<0) {
        (void)pthread_cancel(owner);
        (void)pthread_join(owner,&owner_result);
        (void)unlink(ready_path);
        return 2;
    }
    (void)close(ready);
    (void)unlink(ready_path);
    if (pthread_cancel(owner)) return 3;
    if (pthread_join(owner,&owner_result)) return 2;
    uint32_t report[]={(uint32_t)(uintptr_t)owner_result==(uint32_t)(uintptr_t)PTHREAD_CANCELED,
        dlopen("/tmp/java-loader-cancel.so.wasm",RTLD_NOW)==0};
    return write(1,report,sizeof(report))==(ssize_t)sizeof(report) ? 0 : 4;
}
static void *loader_cancel_close(void *handle) {
    return (void *)(intptr_t)dlclose(handle);
}
static int loader_destructor_cancel_probe(void) {
    pthread_t closer;
    void *library=dlopen("/tmp/java-loader-dtor-cancel.so.wasm",RTLD_NOW);
    void *close_result=0;
    const char ready_path[]="/tmp/java-loader-dtor-cancel.ready";
    (void)unlink(ready_path);
    if(!library)return 1;
    if(pthread_create(&closer,0,loader_cancel_close,library))return 2;
    int ready=-1;
    for(unsigned attempt=0;attempt<10000;attempt++){
        ready=open(ready_path,O_RDONLY);
        if(ready>=0)break;
        if(errno!=ENOENT)break;
        usleep(1000);
    }
    if(ready<0){
        (void)pthread_cancel(closer);
        (void)pthread_join(closer,&close_result);
        (void)unlink(ready_path);
        return 3;
    }
    (void)close(ready);
    (void)unlink(ready_path);
    if(pthread_cancel(closer))return 4;
    if(pthread_join(closer,&close_result))return 5;
    void *failed=dlopen("/tmp/java-loader-dtor-cancel.so.wasm",RTLD_NOW);
    void *unrelated=dlopen("/tmp/java-cleanup.so.wasm",RTLD_NOW);
    uint32_t report[]={
        (uint32_t)(uintptr_t)close_result==(uint32_t)(uintptr_t)PTHREAD_CANCELED,
        failed==0,
        unrelated && dlsym(unrelated,"java_atfork_child")!=0};
    if(write(1,report,sizeof(report))!=(ssize_t)sizeof(report))return 6;
    return report[0]&&report[1]&&report[2]?0:7;
}
static int atfork_loader_probe(void) {
    int failure=0,pid=-1,wait_status=-1,descriptors[2]={-1,-1};
    unsigned child_state=0;
    void *library=dlopen("/tmp/java-cleanup.so.wasm",RTLD_NOW);
    if(!library){failure=10;goto done;}
    void (*prepare)(void)=(void (*)(void))dlsym(library,"java_atfork_prepare");
    void (*parent)(void)=(void (*)(void))dlsym(library,"java_atfork_parent");
    void (*child)(void)=(void (*)(void))dlsym(library,"java_atfork_child");
    if(!prepare||!parent||!child||pthread_atfork(prepare,parent,child)){failure=11;goto done;}
    if(dlclose(library)!=-1||errno!=EINVAL){failure=12;goto done;}
    if(pipe(descriptors)){failure=13;goto done;}
    pid=fork();
    if(pid==0){unsigned state=13;write(descriptors[1],&state,sizeof(state));_exit(0);}
    if(pid<0)failure=14;
    if(pid>0){if(waitpid(pid,&wait_status,0)!=pid)failure=15;
        if(read(descriptors[0],&child_state,sizeof(child_state))!=sizeof(child_state))failure=16;}
done:
    if(descriptors[0]>=0)close(descriptors[0]);
    if(descriptors[1]>=0)close(descriptors[1]);
    uint32_t report[]={(uint32_t)failure,0,12,child_state,wait_status==0?0:1};
    return write(1,report,sizeof(report))==(ssize_t)sizeof(report)?0:17;
}
static void *reuse(void *unused) { (void)unused; many(124); many(124); return 0; }
static void *lease_worker(void *pointer) {
    cleanup_payload *data=pointer;
    cleanup_argument argument;
    cleanup_argument_init(&argument,1,data);
    pthread_cleanup_push(handler,&argument);
    cleanup_notify(&data->ready); cleanup_await(&data->go);
    pthread_cleanup_pop(0);
    cleanup_notify(&data->done); cleanup_await(&data->finish);
    return 0;
}
int main(int argc,char **argv) {
    if (argc>1 && !strcmp(argv[1],"cancel")) return cancellation_probe();
    if (argc>1 && !strcmp(argv[1],"clockwait-cancel")) return clockwait_cancellation_probe();
    if (argc>1 && !strcmp(argv[1],"buffered-stdio-cancel")) return buffered_stdio_cancellation_probe();
    if (argc>1 && !strcmp(argv[1],"stdio-points")) return stdio_point_cancellation_probe();
    if (argc>1 && !strcmp(argv[1],"creat-cancel")) return creat_cancel_probe();
    if (argc>1 && !strcmp(argv[1],"loader-cancel")) return loader_cancel_probe();
    if (argc>1 && !strcmp(argv[1],"loader-dtor-cancel")) return loader_destructor_cancel_probe();
    if (argc>1 && !strcmp(argv[1],"atfork")) return atfork_loader_probe();
    if (argc>1 && !strcmp(argv[1],"after-exec")) { uint32_t value=999; return write(1,&value,4)==4 ? 0 : 90; }
    if (argc>1) { uint32_t value=777; write(1,&value,4); many(128); return 91; }
    void *library=dlopen("/tmp/java-cleanup.so.wasm",RTLD_NOW);
    if (!library) return 92;
    start=(void *(*)(void *))dlsym(library,"java_cleanup_start");
    handler=(void (*)(void *))dlsym(library,"java_cleanup_handler");
    if (!start || !handler) return 93;
    record(pthread_key_create(&key,key_destructor));
    pthread_t thread; void *result=0;
    record(pthread_create(&thread,0,reuse,0)); record(pthread_join(thread,&result)); record(noops);
    for (unsigned mode=0;mode<2;mode++) {
        reset(0,mode);
        pthread_attr_t attr;
        record(pthread_attr_init(&attr)); record(pthread_attr_setstacksize(&attr,PTHREAD_STACK_MIN));
        record(pthread_create(&thread,&attr,start,&payload[0])); record(pthread_attr_destroy(&attr));
        record(pthread_join(thread,&result)); record((int)(uintptr_t)result); report(&stats[0]);
    }
    reset(0,4);
    record(pthread_create(&thread,0,start,&payload[0])); record(pthread_join(thread,&result));
    record((int)(uintptr_t)result); report(&stats[0]);
    reset(0,2);
    record(pthread_create(&thread,0,start,&payload[0])); cleanup_await(&payload[0].ready);
    record(pthread_detach(thread)); record(dlclose(library)); cleanup_notify(&payload[0].go);
    cleanup_await(&payload[0].done); usleep(1000); report(&stats[0]);
    int descriptors[2]; if (pipe(descriptors)) return 94;
    reset(0,3); payload[0].read_fd=descriptors[0]; payload[0].write_fd=descriptors[1];
    record(pthread_create(&thread,0,start,&payload[0])); record(pthread_join(thread,&result));
    report(&stats[0]); close(descriptors[0]); close(descriptors[1]);
    /* The only DSO interest is a not-yet-called cleanup registration. */
    reset(0,0); record(pthread_create(&thread,0,lease_worker,&payload[0]));
    cleanup_await(&payload[0].ready); record(dlclose(library));
    if (pipe(descriptors)) return 94;
    int child=fork();
    if (!child) { int closed=dlclose(library); write(descriptors[1],&closed,4); _exit(0); }
    int status=-1,closed=-99;
    record(waitpid(child,&status,0)==child); record(status);
    record(read(descriptors[0],&closed,4)); record(closed);
    close(descriptors[0]); close(descriptors[1]); record(dlclose(library));
    cleanup_notify(&payload[0].go); cleanup_await(&payload[0].done);
    record(dlclose(library)); record(stats[0].calls);
    cleanup_notify(&payload[0].finish); record(pthread_join(thread,&result));
    record(pthread_key_delete(key));
    return write(1,output,count*4)==(ssize_t)(count*4) ? 0 : 95;
}
