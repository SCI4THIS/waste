;; Indefinite libc word waits retain their continuations without claiming
;; terminal input or a guest timer. The host sends each signal after PARK.
(module
  (import "waste_kernel" "wait_word_v1" (func $wait (param i32 i32 i32 i64) (result i32)))
  (import "waste_kernel" "wake_word_v1" (func $wake (param i32 i32) (result i32)))
  (import "env" "sigaction" (func $action (param i32 i32 i32) (result i32)))
  (import "env" "exit" (func $exit (param i32)))
  (memory (export "memory") 1 1 shared)
  (global $caught (mut i32) (i32.const 0))
  ;; env.sigaction takes the function index, here four imports precede it.
  (data (i32.const 128) "\04\00\00\00")
  (func $handler (param i32) local.get 0 global.set $caught)
  (func (export "__errno_location") (result i32) i32.const 0)
  (func (export "setup") (result i32)
    i32.const 10 i32.const 128 i32.const 0 call $action)
  (func (export "wait") (result i32)
    i32.const 0 global.set $caught
    i32.const 64 i32.const 0 i32.const 0 i64.const 0 call $wait)
  (func (export "caught") (result i32) global.get $caught)
  (func (export "late_wake") (result i32) i32.const 64 i32.const -1 call $wake)
  (func (export "done") i32.const 0 call $exit))
(assert_return (invoke "setup") (i32.const 0))
(assert_return (invoke "wait") (i32.const -4))
(assert_return (invoke "caught") (i32.const 10))
(assert_return (invoke "wait") (i32.const -4))
(assert_return (invoke "caught") (i32.const 10))
(assert_return (invoke "late_wake") (i32.const 0))
(invoke "done")
