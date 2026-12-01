;; Processor capacity is for the guest session and preserves errno.
(module $cpu
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "sysconf" (func $sysconf (param i32) (result i32)))
  (import "libc" "__errno_location" (func $errno (result i32)))
  (func (export "query") (param $selector i32) (result i32)
    call $errno i32.const 71 i32.store
    local.get $selector call $sysconf i32.const 1 i32.eq
    call $errno i32.load i32.const 71 i32.eq i32.and))
(assert_return (invoke $cpu "query" (i32.const 83)) (i32.const 1))
(assert_return (invoke $cpu "query" (i32.const 84)) (i32.const 1))
