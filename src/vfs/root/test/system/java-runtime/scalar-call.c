/* Mixed-width FFI and raw bridge observations; expected values belong to WAST. */
#include "scalar-call-probe.h"
#include <ffi.h>
#include <dlfcn.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <signal.h>
#include "scalar-max.h"
static uint32_t output[192];static unsigned used,calls,callbacks;
static ffi_cif block_cif;
static ffi_type *block_types[]={&ffi_type_pointer,&ffi_type_uint32};
static uint32_t signal_seen;
static volatile sig_atomic_t signal_value;
static void emit(uint32_t value){output[used++]=value;}
static int32_t integer(int32_t value){__atomic_add_fetch(&calls,1,__ATOMIC_RELAXED);return value;}
static int64_t wide(int64_t value){__atomic_add_fetch(&calls,1,__ATOMIC_RELAXED);usleep(1000);return value+7;}
static float real32(float value){return value;}
static double real64(double value){return value;}
static void *pointer(void *value){return value;}
static void nothing(void){__atomic_add_fetch(&calls,1,__ATOMIC_RELAXED);}
static signed char signed8(signed char value){return value-1;}
static unsigned char unsigned8(unsigned char value){return value+1;}
static short signed16(short value){return value-1;}
static unsigned short unsigned16(unsigned short value){return value+1;}
static double mixed(int a,long long b,float c,double d){__atomic_add_fetch(&calls,1,__ATOMIC_RELAXED);return a+(int)(b>>32)+(int)(uint32_t)b+c+d;}
static void park(void){static uint32_t word;write(1,"SCAL",4);waste_wait_word(&word,0,WASTE_WAIT_CLOCK_NONE,0);}
static void trap(void){write(1,"SCAL",4);__builtin_trap();}
static int callback(int a,long long b){
    __atomic_add_fetch(&callbacks,1,__ATOMIC_RELAXED);
    ffi_cif cif;ffi_type *types[]={&ffi_type_sint64};void *values[]={&b};long long result=0;
    if(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_sint64,types)!=FFI_OK)_exit(90);
    ffi_call(&cif,FFI_FN(wide),&result,values);usleep(1000);
    return a+(int)(result>>32)+(int)(uint32_t)result;
}
static void caught(int number){
    (void)number;int saved=errno,value=31,result=0;
    ffi_cif cif;ffi_type *types[]={&ffi_type_sint32};void *values[]={&value};
    if(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_sint32,types)!=FFI_OK)signal_value=-1;
    else {ffi_call(&cif,FFI_FN(integer),&result,values);signal_value=result;}
    errno=saved;scalar_ready(&signal_seen);
}
static void configure(scalar_probe *probe,uint32_t target,uint32_t action,int ffi) {
    *probe=(scalar_probe){0};probe->target=target;probe->use_ffi=ffi;
    probe->values[0]=(uint32_t)(uintptr_t)probe->words;probe->values[1]=action;
    for(unsigned i=0;i<2;i++)probe->arguments[i]=(waste_scalar_argument){WASTE_SCALAR_I32,(uint32_t)(uintptr_t)&probe->values[i]};
    probe->request=(waste_scalar_request){1,0,2,WASTE_SCALAR_I32,(uint32_t)(uintptr_t)probe->arguments,(uint32_t)(uintptr_t)&probe->result};
}
static void *run(void *pointer) {
    scalar_probe *probe=pointer;errno=81;
    if(probe->use_ffi){void *values[]={&probe->values[0],&probe->values[1]};ffi_call(&block_cif,FFI_FN((uintptr_t)probe->target),&probe->result,values);}
    else probe->status=waste_call_scalar(probe->target,&probe->request);
    return (void *)(uintptr_t)errno;
}
static void narrow(ffi_type *type,void (*function)(void),void *argument) {
    ffi_cif cif;ffi_type *types[]={type};void *values[]={argument};uint32_t result=0;
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,type,types));ffi_call(&cif,function,&result,values);emit(result);
}
int main(int argc,char **argv) {
    if(argc>1){
        ffi_cif cif;
        if(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,0,&ffi_type_void,NULL)!=FFI_OK)return 3;
        ffi_call(&cif,!strcmp(argv[1],"park")?FFI_FN(park):FFI_FN(trap),NULL,NULL);return 4;
    }
    emit(sizeof(ffi_cif));emit(sizeof(ffi_arg));emit(ffi_get_closure_size());
    ffi_cif cif;ffi_type *one[]={&ffi_type_sint32};int32_t iv=(int32_t)0x87654321;uint32_t ir=0;void *ivalues[]={&iv};
    errno=73;emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_sint32,one));
    ffi_call(&cif,FFI_FN(integer),&ir,ivalues);emit(ir);emit(errno);
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,0,&ffi_type_void,NULL));ffi_call(&cif,FFI_FN(nothing),NULL,NULL);emit(calls);
    signed char s8=-8;unsigned char u8=250;short s16=-1234;unsigned short u16=65000;
    narrow(&ffi_type_sint8,FFI_FN(signed8),&s8);narrow(&ffi_type_uint8,FFI_FN(unsigned8),&u8);
    narrow(&ffi_type_sint16,FFI_FN(signed16),&s16);narrow(&ffi_type_uint16,FFI_FN(unsigned16),&u16);
    _Alignas(8) unsigned char inputs[40],result[24];memset(inputs,0xa5,sizeof(inputs));memset(result,0x5a,sizeof(result));
    int a=-7;int64_t b=INT64_C(0x100000003);float c=2.5;double d=9.25;
    memcpy(inputs+4,&b,8);memcpy(inputs+16,&c,4);memcpy(inputs+28,&d,8);
    ffi_type *types[]={&ffi_type_sint32,&ffi_type_sint64,&ffi_type_float,&ffi_type_double};
    void *values[]={&a,inputs+4,inputs+16,inputs+28};
    emit((uintptr_t)(inputs+4)%8);emit((uintptr_t)(inputs+28)%8);emit((uintptr_t)(result+4)%8);
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,4,&ffi_type_double,types));ffi_call(&cif,FFI_FN(mixed),result+4,values);
    double observed;memcpy(&observed,result+4,8);emit(observed==8.75);emit(result[3]);emit(result[12]);emit(inputs[3]);emit(inputs[12]);
    uint64_t bits64[]={UINT64_C(0x7ff8123456789abc),UINT64_C(0x8000000000000000)};
    for(unsigned i=0;i<2;i++){
        memcpy(inputs+4,bits64+i,8);void *args[]={inputs+4};ffi_type *sig[]={&ffi_type_double};
        emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_double,sig));ffi_call(&cif,FFI_FN(real64),result+4,args);
        uint64_t bits=0;memcpy(&bits,result+4,8);emit(bits==bits64[i]);
    }
    uint32_t bits32[]={0x7fc12345u,0x80000000u};
    for(unsigned i=0;i<2;i++){
        memcpy(inputs+1,bits32+i,4);void *args[]={inputs+1};ffi_type *sig[]={&ffi_type_float};
        emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_float,sig));ffi_call(&cif,FFI_FN(real32),result+1,args);
        uint32_t bits=0;memcpy(&bits,result+1,4);emit(bits==bits32[i]);
    }
    void *pv=(void *)(uintptr_t)0x81234567u,*pr=NULL;void *pvalues[]={&pv};ffi_type *ptypes[]={&ffi_type_pointer};
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_pointer,ptypes));ffi_call(&cif,FFI_FN(pointer),&pr,pvalues);emit(pr==pv);
    ffi_type *elements[]={&ffi_type_sint32,NULL};
    ffi_type aggregate={0,0,FFI_TYPE_STRUCT,elements},bad=ffi_type_sint32;bad.size=8;
    emit(ffi_prep_cif(&cif,(ffi_abi)0,1,&ffi_type_sint32,one));
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,0,&aggregate,NULL));
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,0,&ffi_type_longdouble,NULL));
    emit(ffi_prep_cif_var(&cif,FFI_DEFAULT_ABI,1,1,&ffi_type_sint32,one));
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&bad,one));emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,258,&ffi_type_sint32,one));
    ffi_type *wide_types[257];void *wide_values[257];int32_t numbers[257];
    for(unsigned i=0;i<257;i++){wide_types[i]=&ffi_type_sint32;numbers[i]=(int32_t)i+1;wide_values[i]=numbers+i;}
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,257,&ffi_type_sint32,wide_types));ffi_call(&cif,FFI_FN(scalar_max257),&ir,wide_values);emit(ir);
    emit(scalar_typed_max(numbers));
    waste_scalar_argument argument={WASTE_SCALAR_I32,(uint32_t)(uintptr_t)&iv};
    waste_scalar_request request={1,0,1,WASTE_SCALAR_I32,(uint32_t)(uintptr_t)&argument,(uint32_t)(uintptr_t)&ir};
    uint32_t target=(uint32_t)(uintptr_t)integer;unsigned before=calls;
    emit(waste_call_scalar(0,&request));request.flags=1;emit(waste_call_scalar(target,&request));request.flags=0;
    argument.type=WASTE_SCALAR_F32;emit(waste_call_scalar(target,&request));argument.type=WASTE_SCALAR_I32;
    request.arguments=UINT32_MAX-3;emit(waste_call_scalar(target,&request));request.arguments=(uint32_t)(uintptr_t)&argument;
    request.result=UINT32_MAX-3;emit(waste_call_scalar(target,&request));emit(calls==before);
    void *library=dlopen("/tmp/java-scalar.so.wasm",RTLD_NOW);
    uint32_t block=library?(uint32_t)(uintptr_t)dlsym(library,"java_scalar_block"):0;emit(library!=NULL);emit(block!=0);
    if(!block)return 5;
    emit(ffi_prep_cif(&block_cif,FFI_DEFAULT_ABI,2,&ffi_type_sint32,block_types));
    struct sigaction action={0};action.sa_handler=caught;action.sa_flags=SA_RESTART;
    int action_status=sigaction(SIGUSR1,&action,NULL),block_status,kill_status,restore_status;
    sigset_t mask,old_mask;sigemptyset(&mask);sigaddset(&mask,SIGUSR1);
    static scalar_probe probes[2];pthread_t threads[2]={0};void *joined=NULL;uint32_t alternate=17;
    configure(&probes[0],block,(uint32_t)(uintptr_t)callback,0);
    emit(pthread_create(&threads[0],NULL,run,&probes[0]));scalar_wait(probes[0].words);
    emit(dlclose(library)==-1);emit(errno);
    probes[0].request.version=0;probes[0].request.result=(uint32_t)(uintptr_t)&alternate;
    probes[0].values[0]=0;probes[0].arguments[0].type=WASTE_SCALAR_F64;
    block_status=sigprocmask(SIG_BLOCK,&mask,&old_mask);kill_status=kill(getpid(),SIGUSR1);
    scalar_wait(&signal_seen);restore_status=sigprocmask(SIG_SETMASK,&old_mask,NULL);
    scalar_ready(probes[0].words+1);emit(pthread_join(threads[0],&joined));emit((uintptr_t)joined);
    emit(probes[0].status);emit(probes[0].result);emit(alternate);emit(probes[0].words[2]);emit(callbacks);
    for(unsigned i=0;i<2;i++){
        configure(&probes[i],block,(uint32_t)(uintptr_t)callback,1);emit(pthread_create(&threads[i],NULL,run,&probes[i]));
    }
    for(unsigned i=0;i<2;i++)scalar_wait(probes[i].words);
    emit(dlclose(library)==-1);
    for(unsigned i=0;i<2;i++)scalar_ready(probes[i].words+1);
    for(unsigned i=0;i<2;i++){
        emit(pthread_join(threads[i],&joined));emit((uintptr_t)joined);emit(probes[i].result);emit(probes[i].words[2]);
    }
    emit(callbacks);
    configure(&probes[0],block,1,0);emit(pthread_create(&threads[0],NULL,run,&probes[0]));
    emit(pthread_join(threads[0],&joined));emit((uintptr_t)joined);
    configure(&probes[0],block,2,0);int pipefd[2];emit(pipe(pipefd));
    emit(waste_call_scalar(block,&probes[0].request));
    if(!probes[0].result){uint32_t report=1;_exit(write(pipefd[1],&report,4)==4?0:6);}
    int status=-1;emit(waitpid((pid_t)probes[0].result,&status,0)==(pid_t)probes[0].result);emit(status);
    uint32_t report=0;emit(read(pipefd[0],&report,4));emit(report);emit(close(pipefd[0]));emit(close(pipefd[1]));
    void *mapping=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    emit(mapping!=MAP_FAILED);
    if(mapping==MAP_FAILED)return 7;
    configure(&probes[0],block,(uint32_t)(uintptr_t)callback,0);
    probes[0].request.result=(uint32_t)(uintptr_t)mapping+4;
    emit(pthread_create(&threads[0],NULL,run,&probes[0]));scalar_wait(probes[0].words);
    emit(munmap(mapping,65536));
    void *replacement=mmap(mapping,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    emit(replacement==mapping);
    if(replacement!=mapping)return 8;
    uint32_t *marker=(uint32_t *)((char *)replacement+4);*marker=0x12345678;
    scalar_ready(probes[0].words+1);emit(pthread_join(threads[0],&joined));emit((uintptr_t)joined);
    emit(probes[0].status);emit(probes[0].words[2]);emit(*marker);emit(munmap(replacement,65536));emit(callbacks);
    int64_t negative=INT64_MIN+1,negative_result=0;ffi_type *negative_types[]={&ffi_type_sint64};void *negative_values[]={&negative};
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_sint64,negative_types));
    ffi_call(&cif,FFI_FN(wide),&negative_result,negative_values);emit(negative_result==INT64_MIN+8);
    emit(ffi_prep_cif(&cif,FFI_DEFAULT_ABI,1,&ffi_type_sint32,one));before=calls;
    ffi_call(&cif,FFI_FN(integer),NULL,ivalues);emit(calls==before+1);
    emit(action_status);emit(block_status);emit(kill_status);emit(restore_status);emit(signal_value);emit(signal_seen);
    emit(dlclose(library));request=(waste_scalar_request){1,0,2,WASTE_SCALAR_I32,(uint32_t)(uintptr_t)probes[0].arguments,(uint32_t)(uintptr_t)&ir};
    emit(waste_call_scalar(block,&request));
    return write(1,output,used*sizeof(*output))==(ssize_t)(used*sizeof(*output))?0:1;
}
