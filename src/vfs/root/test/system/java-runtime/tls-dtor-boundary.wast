;; The private DSO lease import enforces profile and scalar ABI boundaries.
(module $raw
  (import "waste_kernel" "callback_retain_dso_v1" (func $retain (param i32 i32) (result i32)))
  (func (export "retain") (result i32) i32.const 1 i32.const 0 call $retain))
(assert_return (invoke $raw "retain") (i32.const -38))
(assert_unlinkable (module (import "waste_kernel" "callback_retain_dso_v1" (func (param i64 i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "callback_retain_dso_v1" (func (param i32 i32) (result i64)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "callback_retain_dso_v1" (func (param i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "callback_retain_dso_v1" (func (param i32 i32 i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "callback_retain_dso_v1" (func (param i32 i32)))) "function import type mismatch")
;; Once ownership is read-only metadata, private to shared-v1 thread contexts.
(module $raw-once
  (import "waste_kernel" "once_owned_v1" (func $owned (result i32)))
  (func (export "owned") (result i32) call $owned))
(assert_return (invoke $raw-once "owned") (i32.const -38))
(assert_unlinkable (module (import "waste_kernel" "once_owned_v1" (func (param i32) (result i32)))) "function import type mismatch")
(assert_unlinkable (module (import "waste_kernel" "once_owned_v1" (func (result i64)))) "function import type mismatch")
