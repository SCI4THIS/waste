;; Real dlopen/GOT admission through a bounded process table.
;; Embedded PIC modules export value=42 and call the registered root's mark ctor.
;; The two modules differ only in dylink memory/table demand (16 bytes; 7 or 3 slots).
(module $root
 (import "env" "open" (func $open (param i32 i32 i32) (result i32)))
 (import "env" "write" (func $write (param i32 i32 i32) (result i32)))
 (import "env" "close" (func $close (param i32) (result i32)))
 (import "waste_kernel" "dlopen_v1" (func $load (param i32 i32 i32) (result i32)))
 (import "waste_kernel" "dlclose_v1" (func $unload (param i32) (result i32)))
 (memory 1) (table 2 8 funcref)
 (global $runs (mut i32) (i32.const 0))
 (global $handle (mut i32) (i32.const 0))
 (func (export "mark") global.get $runs i32.const 1 i32.add global.set $runs)
 (func (export "runs") (result i32) global.get $runs)
 (func (export "size") (result i32) table.size)
 (func (export "pages") (result i32) memory.size)
 (data (i32.const 0) "/tmp/table-large.so.wasm\00")
 (data (i32.const 32) "/tmp/table-fit.so.wasm\00")
 (data (i32.const 64) "/tmp/table-got.so.wasm\00")
 (data (i32.const 256) "\00\61\73\6d\01\00\00\00\01\08\02\60\00\00\60\00\01\7f\02\1d\01\14\74\61\62\6c\65\2d\61\64\6d\69\73\73\69\6f\6e\2d\72\6f\6f\74\04\6d\61\72\6b\00\00\03\03\02\01\00\07\1d\02\05\76\61\6c\75\65\00\01\11\5f\5f\77\61\73\6d\5f\63\61\6c\6c\5f\63\74\6f\72\73\00\02\0a\0b\02\04\00\41\2a\0b\04\00\10\00\0b\00\0f\08\64\79\6c\69\6e\6b\2e\30\01\04\10\00\07\00")
 (data (i32.const 512) "\00\61\73\6d\01\00\00\00\01\08\02\60\00\00\60\00\01\7f\02\1d\01\14\74\61\62\6c\65\2d\61\64\6d\69\73\73\69\6f\6e\2d\72\6f\6f\74\04\6d\61\72\6b\00\00\03\03\02\01\00\07\1d\02\05\76\61\6c\75\65\00\01\11\5f\5f\77\61\73\6d\5f\63\61\6c\6c\5f\63\74\6f\72\73\00\02\0a\0b\02\04\00\41\2a\0b\04\00\10\00\0b\00\0f\08\64\79\6c\69\6e\6b\2e\30\01\04\10\00\03\00")
 (data (i32.const 768) "\00\61\73\6d\01\00\00\00\01\08\02\60\00\01\7f\60\00\00\02\33\03\03\65\6e\76\06\6d\65\6d\6f\72\79\02\00\01\08\47\4f\54\2e\66\75\6e\63\04\6c\61\74\65\03\7f\01\07\47\4f\54\2e\6d\65\6d\07\63\6f\75\6e\74\65\72\03\7f\01\03\03\02\00\01\07\1e\02\06\74\61\72\67\65\74\00\00\11\5f\5f\77\61\73\6d\5f\63\61\6c\6c\5f\63\74\6f\72\73\00\01\0a\16\02\04\00\23\00\0b\0f\00\23\01\23\01\28\02\00\41\01\6a\36\02\00\0b\00\0f\08\64\79\6c\69\6e\6b\2e\30\01\04\00\00\00\00")
 (func $save (param $path i32) (param $bytes i32) (param $length i32) (result i32) (local $fd i32) (local $written i32)
  local.get $path i32.const 577 i32.const 384 call $open local.tee $fd
  i32.const 0 i32.lt_s if (result i32) i32.const -1 else
   local.get $fd local.get $bytes local.get $length call $write local.set $written
   local.get $fd call $close drop local.get $written end)
 (func (export "stage") (result i32)
  i32.const 0 i32.const 256 i32.const 115 call $save i32.const 115 i32.eq
  i32.const 32 i32.const 512 i32.const 115 call $save i32.const 115 i32.eq
  i32.and
  i32.const 64 i32.const 768 i32.const 149 call $save i32.const 149 i32.eq
  i32.and
 )
 (func (export "large") (result i32) i32.const 0 i32.const 24 i32.const 2 call $load global.set $handle global.get $handle i32.const 0 i32.ne)
 (func (export "fit") (result i32) i32.const 32 i32.const 22 i32.const 2 call $load global.set $handle global.get $handle i32.const 0 i32.ne)
 (func (export "unload") (result i32) global.get $handle call $unload))
(register "table-admission-root" $root)
(assert_return (invoke $root "stage") (i32.const 1))
(assert_return (invoke $root "large") (i32.const 0))
(assert_return (invoke $root "size") (i32.const 2))
(assert_return (invoke $root "pages") (i32.const 1))
(assert_return (invoke $root "runs") (i32.const 0))
(assert_return (invoke $root "fit") (i32.const 1))
(assert_return (invoke $root "size") (i32.const 5))
(assert_return (invoke $root "runs") (i32.const 1))
(assert_return (invoke $root "unload") (i32.const 0))

;; A full table refuses a new GOT function slot, while an existing slot is reusable.
(module $full
 (import "waste_kernel" "dlopen_v1" (func $load (param i32 i32 i32) (result i32)))
 (import "waste_kernel" "dlclose_v1" (func $unload (param i32) (result i32)))
 (memory 1) (table 0 0 funcref)
 (global (export "counter") i32 (i32.const 64))
 (global $handle (mut i32) (i32.const 0))
 (data (i32.const 0) "/tmp/table-got.so.wasm\00")
 (func $late (export "late") (result i32) i32.const 42)
 (func (export "load") (result i32) i32.const 0 i32.const 22 i32.const 2 call $load global.set $handle global.get $handle i32.const 0 i32.ne)
 (func (export "size") (result i32) table.size)
 (func (export "runs") (result i32) i32.const 64 i32.load)
 (func (export "unload") (result i32) global.get $handle call $unload))
(assert_return (invoke $full "load") (i32.const 0))
(assert_return (invoke $full "size") (i32.const 0))
(assert_return (invoke $full "runs") (i32.const 0))
(module $reuse
 (import "waste_kernel" "dlopen_v1" (func $load (param i32 i32 i32) (result i32)))
 (import "waste_kernel" "dlclose_v1" (func $unload (param i32) (result i32)))
 (memory 1) (table 2 2 funcref)
 (global (export "counter") i32 (i32.const 64))
 (global $handle (mut i32) (i32.const 0))
 (data (i32.const 0) "/tmp/table-got.so.wasm\00")
 (func $late (export "late") (result i32) i32.const 42)
 (elem (i32.const 1) $late)
 (func (export "load") (result i32) i32.const 0 i32.const 22 i32.const 2 call $load global.set $handle global.get $handle i32.const 0 i32.ne)
 (func (export "size") (result i32) table.size)
 (func (export "runs") (result i32) i32.const 64 i32.load)
 (func (export "unload") (result i32) global.get $handle call $unload))
(assert_return (invoke $reuse "load") (i32.const 1))
(assert_return (invoke $reuse "size") (i32.const 2))
(assert_return (invoke $reuse "runs") (i32.const 1))
(assert_return (invoke $reuse "unload") (i32.const 0))
