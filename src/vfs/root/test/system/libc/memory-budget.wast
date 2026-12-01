;; The legacy libc wrapper exposes the same versioned budget snapshot.
(module $budget
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "waste_get_memory_budget" (func $query (param i32) (result i32)))
  (import "libc" "__errno_location" (func $errno (result i32)))
  (func (export "query") (result i32)
    (local $flags i32)
    call $errno i32.const 71 i32.store
    i32.const 181000 call $query i32.eqz
    call $errno i32.load i32.const 71 i32.eq i32.and
    i32.const 181000 i32.load i32.const 1 i32.eq i32.and
    i32.const 181004 i32.load local.tee $flags i32.const 1 i32.le_u i32.and
    local.get $flags i32.eqz
    if (result i32)
      i32.const 181008 i64.load i64.eqz
      i32.const 181016 i64.load i64.eqz i32.and
      i32.const 181024 i64.load i64.eqz i32.and
    else
      i32.const 181016 i64.load i32.const 181024 i64.load i64.le_u
      i32.const 181024 i64.load i32.const 181008 i64.load i64.le_u i32.and
    end i32.and)
  (func (export "null") (result i32)
    i32.const 0 call $query i32.const -1 i32.eq
    call $errno i32.load i32.const 14 i32.eq i32.and))
(assert_return (invoke $budget "query") (i32.const 1))
(assert_return (invoke $budget "null") (i32.const 1))
