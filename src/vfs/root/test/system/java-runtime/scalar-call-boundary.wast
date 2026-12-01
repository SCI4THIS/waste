;; Only ordinary application execution admits a scalar request.
(module (import "waste_kernel" "call_scalar_v1" (func $call (param i32 i32) (result i32)))
  (func (export "call") (result i32) i32.const 1 i32.const 0 call $call))
(assert_return (invoke "call") (i32.const -38))
(assert_unlinkable (module (import "waste_kernel" "call_scalar_v1" (func (param i64 i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "call_scalar_v1" (func (param i32 i32) (result i64)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "call_scalar_v1" (func (param i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "call_scalar_v1" (func (param i32 i32)))) "function import type mismatch")
