;; The stack-preserving dispatcher is versioned separately from v1.
(module $raw
  (import "waste_kernel" "thread_set_finalizer_v2" (func $bind (param i32) (result i32)))
  (func (export "bind") (result i32) i32.const 1 call $bind))
(assert_return (invoke $raw "bind") (i32.const -38))
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v2" (func (param i64) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v2" (func (param i32) (result i64)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v2" (func (param i32 i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v2" (func (param i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v2" (func (result i32)))) "function import type mismatch")
