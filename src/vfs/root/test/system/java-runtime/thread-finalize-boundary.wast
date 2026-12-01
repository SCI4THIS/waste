;; The private dispatcher requires an actual shared-v1 application.
(module
  (import "waste_kernel" "thread_set_finalizer_v1" (func $bind (param i32) (result i32)))
  (memory 1 1 shared)
  (func (export "bind") (param i32) (result i32) local.get 0 call $bind))
(assert_return (invoke "bind" (i32.const 0)) (i32.const -38))
(assert_return (invoke "bind" (i32.const -1)) (i32.const -38))
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v1" (func (param i64) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v1" (func (param i32) (result i64)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v1" (func (param i32 i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "thread_set_finalizer_v1" (func (param i32)))) "function import type mismatch")
