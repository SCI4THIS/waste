;; The session budget snapshot is typed, bounded, and explicitly accounted.
(module $budget
  (import "waste_kernel" "memory_budget_v1" (func $query (param i32 i32) (result i32)))
  (memory 1)
  (func (export "snapshot") (result i32)
    (local $flags i32)
    i32.const 128 i32.const 32 call $query i32.eqz
    i32.const 128 i32.load i32.const 1 i32.eq i32.and
    i32.const 132 i32.load local.tee $flags i32.const 1 i32.le_u i32.and
    local.get $flags i32.eqz
    if (result i32)
      i32.const 136 i64.load i64.eqz
      i32.const 144 i64.load i64.eqz i32.and
      i32.const 152 i64.load i64.eqz i32.and
    else
      i32.const 144 i64.load i32.const 152 i64.load i64.le_u
      i32.const 152 i64.load i32.const 136 i64.load i64.le_u i32.and
    end i32.and)
  (func (export "bad-size") (result i32)
    i32.const 128 i32.const 31 call $query)
  (func (export "bad-pointer") (result i32)
    i32.const 65520 i32.const 32 call $query))
(assert_return (invoke $budget "snapshot") (i32.const 1))
(assert_return (invoke $budget "bad-size") (i32.const -22))
(assert_return (invoke $budget "bad-pointer") (i32.const -14))
(assert_unlinkable (module (import "waste_kernel" "memory_budget_v1" (func (param i32) (result i32)))) "incompatible import type")
(assert_unlinkable (module (import "waste_kernel" "memory_budget_v1" (func (param i32 i64) (result i32)))) "incompatible import type")
(assert_unlinkable (module (import "waste_kernel" "memory_budget_v1" (func (param i32 i32) (result i64)))) "incompatible import type")
