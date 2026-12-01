/* Callback lifetime observations; canonical WAST owns expected values. */
#include "callback-pin.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/wait.h>
static int32_t output[128];static unsigned used;static int output_fd=1;
static void emit(int value){output[used++]=value;}
static int dump(void){return write(output_fd,output,used*4)==(ssize_t)(used*4)?0:1;}
static int root_callback(int value){return value+1;}
static struct {int(*function)(int);uint32_t ready,go;int value,error;} context;
static void *worker(void *unused){
    (void)unused;errno=91;callback_wake(&context.ready);callback_await(&context.go);
    context.value=context.function(7);context.error=errno;return(void *)(uintptr_t)1234;
}
int main(int argc,char **argv){
    errno=88;
    if(argc==3){
        unsigned old=(unsigned)strtoul(argv[1],NULL,10);
        output_fd=atoi(argv[2]);
        int fresh=callback_retain((uintptr_t)root_callback);
        emit(2);emit(fresh>(int)old);emit(callback_release(old));emit(callback_release(fresh));emit(errno);
        return dump();
    }
    int pipes[2];int32_t fork_words[7]={0},exec_words[5]={0};emit(pipe(pipes));
    emit(callback_retain(0));emit(callback_retain(UINT32_MAX));
    emit(callback_release(0));emit(callback_release(UINT32_MAX));emit(errno);
    void *library=dlopen("/tmp/java-callback.so.wasm",RTLD_NOW);emit(library!=NULL);
    int(*function)(int)=library?(int(*)(int))dlsym(library,"java_callback_worker"):NULL;
    emit(function!=NULL);if(!function)return dump();
    int unload_report=-123;
    void(*configure)(int *)=(void(*)(int *))dlsym(library,"java_callback_configure");
    emit(configure!=NULL);if(configure)configure(&unload_report);
    int first=callback_retain((uintptr_t)function),second=callback_retain((uintptr_t)function);
    emit(first>0);emit(second>first);emit(dlclose(library));emit(dlerror()!=NULL);
    emit(function(5));emit(callback_release(first));emit(dlclose(library));emit(dlerror()!=NULL);
    errno=88;emit(callback_release(first));emit(errno);
    pid_t child=fork();emit(child>=0);
    if(!child){
        output_fd=pipes[1];used=0;emit(1);emit(function(2));emit(callback_release(second));emit(dlclose(library));
        emit(unload_report);emit(callback_retain((uintptr_t)function));emit(callback_release(second));
        int status=dump();_exit(status);
    }
    int status=-1;emit(waitpid(child,&status,0)==child);emit(status);
    emit(read(pipes[0],fork_words,sizeof(fork_words)));
    emit(dlclose(library));emit(dlerror()!=NULL);emit(function(1));
    context.function=function;pthread_t thread;int created=pthread_create(&thread,NULL,worker,NULL);emit(created);
    if(!created){
        callback_await(&context.ready);emit(dlclose(library));emit(dlerror()!=NULL);
        callback_wake(&context.go);void *result=NULL;emit(pthread_join(thread,&result));
        emit((uintptr_t)result);emit(context.value);emit(context.error);
    }
    emit(dlclose(library));emit(dlerror()!=NULL);errno=88;emit(callback_release(second));emit(errno);
    emit(dlclose(library));emit(unload_report);emit(callback_retain((uintptr_t)function));emit(callback_release(second));
    void *again=dlopen("/tmp/java-callback.so.wasm",RTLD_NOW);emit(again!=NULL);
    function=again?(int(*)(int))dlsym(again,"java_callback_worker"):NULL;emit(function!=NULL);
    int next=function?callback_retain((uintptr_t)function):-1;emit(next>second);
    emit(callback_release(second));emit(dlclose(again));emit(dlerror()!=NULL);
    emit(function?function(9):-1);emit(callback_release(next));emit(dlclose(again));
    errno=88;int root=callback_retain((uintptr_t)root_callback);emit(root>next);
    int old_root=root;emit(callback_scope_enter());emit(callback_release(root));emit(callback_scope_leave());
    emit(callback_release(root));root=callback_retain((uintptr_t)root_callback);emit(root>old_root);
    child=fork();emit(child>=0);
    if(!child){
        char id[32],fd[32];snprintf(id,sizeof(id),"%u",(unsigned)root);snprintf(fd,sizeof(fd),"%d",pipes[1]);
        char *arguments[]={"/usr/bin/java-callback-exec",id,fd,NULL};
        execv(arguments[0],arguments);_exit(99);
    }
    status=-1;emit(waitpid(child,&status,0)==child);emit(status);
    emit(read(pipes[0],exec_words,sizeof(exec_words)));emit(callback_release(root));emit(errno);
    emit(close(pipes[0]));emit(close(pipes[1]));
    write(1,fork_words,sizeof(fork_words));write(1,exec_words,sizeof(exec_words));
    return dump();
}
