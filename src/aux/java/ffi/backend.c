/* Scalar libffi ABI for OpenJDK Zero, using WASTE's checked table-call import.
 * No generated trampoline code, JS hosting, unchecked function call or varargs. */
#include <ffi.h>
#include <waste/scalar-call.h>
#include <stdint.h>
#include <string.h>

#if defined(WASTE_JAVA_NATIVE_DISPATCH)
#include "native-dispatch.inc"
#else
static int waste_ffi_direct_dispatch(ffi_cif *cif, void (*function)(void),
        void *result, void **values) {
    (void)cif; (void)function; (void)result; (void)values;
    return 0;
}
#endif

_Static_assert(sizeof(ffi_arg)==4 && sizeof(void *)==4,"wasm32 libffi ABI");
static unsigned scalar_kind(const ffi_type *type,int result) {
    if(!type || type->elements)return UINT32_MAX;
    unsigned size=0,align=0,kind=WASTE_SCALAR_I32;
    switch(type->type){
    case FFI_TYPE_VOID:return result && type->size==1 && type->alignment==1 ? WASTE_SCALAR_VOID : UINT32_MAX;
    case FFI_TYPE_UINT8:case FFI_TYPE_SINT8:size=align=1;break;
    case FFI_TYPE_UINT16:case FFI_TYPE_SINT16:size=align=2;break;
    case FFI_TYPE_INT:case FFI_TYPE_UINT32:case FFI_TYPE_SINT32:case FFI_TYPE_POINTER:size=align=4;break;
    case FFI_TYPE_UINT64:case FFI_TYPE_SINT64:size=align=8;kind=WASTE_SCALAR_I64;break;
    case FFI_TYPE_FLOAT:size=align=4;kind=WASTE_SCALAR_F32;break;
    case FFI_TYPE_DOUBLE:size=align=8;kind=WASTE_SCALAR_F64;break;
    default:return UINT32_MAX;
    }
    return type->size==size && type->alignment==align ? kind : UINT32_MAX;
}
ffi_status ffi_prep_cif(ffi_cif *cif,ffi_abi abi,unsigned nargs,ffi_type *result,ffi_type **arguments) {
    if(abi!=FFI_WASTE_WASM32)return FFI_BAD_ABI;
    if(!cif || nargs>WASTE_SCALAR_CALL_MAX_ARGS || (nargs && !arguments) || scalar_kind(result,1)==UINT32_MAX)
        return FFI_BAD_TYPEDEF;
    for(unsigned i=0;i<nargs;i++)if(scalar_kind(arguments[i],0)==UINT32_MAX)return FFI_BAD_TYPEDEF;
    *cif=(ffi_cif){abi,nargs,arguments,result,0,0};return FFI_OK;
}
ffi_status ffi_prep_cif_var(ffi_cif *cif,ffi_abi abi,unsigned fixed,unsigned total,ffi_type *result,ffi_type **arguments) {
    (void)cif;(void)abi;(void)fixed;(void)total;(void)result;(void)arguments;
    return FFI_BAD_ABI;
}
ffi_status ffi_get_struct_offsets(ffi_abi abi,ffi_type *type,size_t *offsets) {
    (void)abi;(void)type;(void)offsets;return FFI_BAD_TYPEDEF;
}
void ffi_call(ffi_cif *cif,void (*function)(void),void *result,void **values) {
    if(!cif || !function || (cif->nargs && !values) || cif->abi!=FFI_WASTE_WASM32 ||
       cif->nargs>WASTE_SCALAR_CALL_MAX_ARGS || scalar_kind(cif->rtype,1)==UINT32_MAX)__builtin_trap();
    if(waste_ffi_direct_dispatch(cif,function,result,values))return;
    waste_scalar_argument arguments[WASTE_SCALAR_CALL_MAX_ARGS];
    uint32_t widened[WASTE_SCALAR_CALL_MAX_ARGS];
    unsigned nargs=cif->nargs,return_type=cif->rtype->type,return_kind=scalar_kind(cif->rtype,1);
    for(unsigned i=0;i<nargs;i++){
        ffi_type *type=cif->arg_types[i];unsigned kind=scalar_kind(type,0);
        if(kind==UINT32_MAX || !values[i])__builtin_trap();
        const void *address=values[i];
        if(type->type==FFI_TYPE_UINT8){uint8_t value;memcpy(&value,address,1);widened[i]=value;address=&widened[i];}
        else if(type->type==FFI_TYPE_SINT8){int8_t value;memcpy(&value,address,1);widened[i]=(uint32_t)(int32_t)value;address=&widened[i];}
        else if(type->type==FFI_TYPE_UINT16){uint16_t value;memcpy(&value,address,2);widened[i]=value;address=&widened[i];}
        else if(type->type==FFI_TYPE_SINT16){int16_t value;memcpy(&value,address,2);widened[i]=(uint32_t)(int32_t)value;address=&widened[i];}
        arguments[i]=(waste_scalar_argument){kind,(uint32_t)(uintptr_t)address};
    }
    uint64_t temporary=0;
    void *destination=result;
    int narrow=return_type==FFI_TYPE_UINT8 || return_type==FFI_TYPE_SINT8 || return_type==FFI_TYPE_UINT16 || return_type==FFI_TYPE_SINT16;
    if(!destination || narrow)destination=&temporary;
    waste_scalar_request request={WASTE_SCALAR_CALL_VERSION,0,nargs,return_kind,
        (uint32_t)(uintptr_t)arguments,(uint32_t)(uintptr_t)destination};
    if(waste_call_scalar((uint32_t)(uintptr_t)function,&request))__builtin_trap();
    if(result && narrow){
        uint32_t value=(uint32_t)temporary;
        if(return_type==FFI_TYPE_UINT8)value=(uint8_t)value;
        else if(return_type==FFI_TYPE_SINT8)value=(uint32_t)(int32_t)(int8_t)value;
        else if(return_type==FFI_TYPE_UINT16)value=(uint16_t)value;
        else value=(uint32_t)(int32_t)(int16_t)value;
        memcpy(result,&value,4);
    }
}
