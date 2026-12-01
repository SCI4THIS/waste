;; Metadata requires a tracked shared application stack and its strict wire ABI.
(module $info
  (import "waste_kernel" "thread_info_v1" (func $info (param i64 i32 i32) (result i32)))
  (memory 1)
  (func (export "query") (result i32) i64.const 0 i32.const 128 i32.const 40 call $info))
(assert_return (invoke $info "query") (i32.const -38))
(assert_unlinkable (module
  (import "waste_kernel" "thread_info_v1" (func (param i32 i32 i32) (result i32))))
  "incompatible import type")
(assert_unlinkable (module
  (import "waste_kernel" "thread_info_v1" (func (param i64 i32) (result i32))))
  "incompatible import type")
(assert_unlinkable (module
  (import "waste_kernel" "thread_info_v1" (func (param i64 i32 i64) (result i32))))
  "incompatible import type")
(assert_unlinkable (module
  (import "waste_kernel" "thread_info_v1" (func (param i64 i32 i32) (result i64))))
  "incompatible import type")
