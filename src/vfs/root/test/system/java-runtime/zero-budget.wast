;; Compiled public memory-budget API: unknown and bounded sessions.
(module $budget
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-budget.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-budget-status\00")
  (func $capture (param $path i32) (param $out i32) (param $count i32) (result i32)
    (local $fd i32) (local $bytes i32)
    local.get $path i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd local.get $out local.get $count call $read local.set $bytes
    local.get $fd call $close drop local.get $bytes)
  (func (export "capture") (result i32) i32.const 180000 i32.const 182000 i32.const 1024 call $capture)
  (func (export "status") (result i32)
    i32.const 181000 i32.const 190000 i32.const 8 call $capture i32.const 2 i32.eq
    i32.const 190000 i32.load16_u i32.const 0x0a30 i32.eq i32.and)
  (func (export "word") (param $offset i32) (result i32)
    i32.const 182000 local.get $offset i32.add i32.load)
  (func (export "snapshot-valid") (param $offset i32) (result i32)
    (local $base i32) (local $flags i32)
    i32.const 182000 local.get $offset i32.add local.tee $base i32.load i32.const 1 i32.eq
    local.get $base i32.load offset=4 local.tee $flags i32.const 1 i32.le_u i32.and
    local.get $flags i32.eqz
    if (result i32)
      local.get $base i64.load offset=8 i64.eqz
      local.get $base i64.load offset=16 i64.eqz i32.and
      local.get $base i64.load offset=24 i64.eqz i32.and
    else
      local.get $base i64.load offset=16 local.get $base i64.load offset=24 i64.le_u
      local.get $base i64.load offset=24 local.get $base i64.load offset=8 i64.le_u i32.and
    end i32.and))
(assert_return (invoke $budget "capture") (i32.const 80))
(assert_return (invoke $budget "status") (i32.const 1))
(assert_return (invoke $budget "snapshot-valid" (i32.const 0)) (i32.const 1))
(assert_return (invoke $budget "snapshot-valid" (i32.const 32)) (i32.const 1))
(assert_return (invoke $budget "word" (i32.const 64)) (i32.const 0))
(assert_return (invoke $budget "word" (i32.const 68)) (i32.const 71))
(assert_return (invoke $budget "word" (i32.const 72)) (i32.const -1))
(assert_return (invoke $budget "word" (i32.const 76)) (i32.const 14))
