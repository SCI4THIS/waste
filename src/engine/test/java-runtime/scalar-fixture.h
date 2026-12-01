#ifndef WASTE_TEST_SCALAR_FIXTURE_H
#define WASTE_TEST_SCALAR_FIXTURE_H
#include "../thread-fixture.h"
#include "../../../vfs/usr/include/waste/abi/scalar-call.h"

static fixture *create_scalar_fixture(void) {
    fixture *f=create_empty();
    if(!f)return NULL;
    static const char wat[]=
        "(module (import \"waste_kernel\" \"call_scalar_v1\" (func $call (param i32 i32) (result i32)))"
        " (import \"lifecycle\" \"sleep\" (func $sleep (param i64)))"
        " (memory 1 4 shared) (table 4 funcref)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global $deadline (export \"deadline\") (mut i64) (i64.const 1000))"
        " (func $target (param i32 i64 f32 f64) (result f64)"
        "  global.get $deadline call $sleep local.get 3)"
        " (elem (i32.const 1) $target)"
        " (func (export \"main\") (result i32) i32.const 1 i32.const 64 call $call))";
    char message[256]={0};uint8_t *bytes=NULL;size_t length=0;
    int ok=waste_wat_compile(wat,sizeof(wat)-1,&bytes,&length,message,sizeof(message))==0 &&
        native_load_module(&f->store,NULL,bytes,length,&f->engine,&f->error)==EXEC_OK;
    free(bytes);
    if(!ok){exec_free(f->engine);f->engine=NULL;destroy(f);return NULL;}
    if(!native_store_add(&f->store,f->engine,NULL,NULL)){
        exec_free(f->engine);f->engine=NULL;destroy(f);return NULL;
    }
    if(exec_find_export(f->engine,"main",&f->main,&f->error)!=EXEC_OK ||
       native_process_capsule_select_entry(native_store_active_capsule(&f->store),f->engine,f->main,NULL,0)){
        destroy(f);return NULL;
    }
    native_store_active_capsule(&f->store)->is_application=1;
    uint32_t words[]={1,0,4,4,96,220};
    uint8_t memory[256]={0};
    for(unsigned i=0;i<6;i++)for(unsigned j=0;j<4;j++)memory[64+i*4+j]=(uint8_t)(words[i]>>(j*8));
    uint32_t arguments[]={1,160,2,172,3,184,4,196};
    for(unsigned i=0;i<8;i++)for(unsigned j=0;j<4;j++)memory[96+i*4+j]=(uint8_t)(arguments[i]>>(j*8));
    memory[160]=7;memory[172]=3;memory[176]=1;
    memory[186]=0x20;memory[187]=0x40;
    memory[202]=0x22;memory[203]=0x40;
    if(exec_memory_write(f->engine->memory,0,memory,sizeof(memory),&f->error)!=EXEC_OK){destroy(f);return NULL;}
    return f;
}
#endif
