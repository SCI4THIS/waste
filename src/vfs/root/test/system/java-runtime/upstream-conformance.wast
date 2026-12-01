;; Upstream Open POSIX and standalone jtreg main tests retain their assertions.
;; The original required exit status is zero; unresolved/unsupported is not pass.
(module $upstream
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/upstream-0.status\00")
  (data (i32.const 180064) "/tmp/upstream-1.status\00")
  (data (i32.const 180128) "/tmp/upstream-2.status\00")
  (data (i32.const 180192) "/tmp/upstream-3.status\00")
  (data (i32.const 180256) "/tmp/upstream-4.status\00")
  (data (i32.const 180320) "/tmp/upstream-5.status\00")
  (data (i32.const 180384) "/tmp/upstream-6.status\00")
  (data (i32.const 180448) "/tmp/upstream-7.status\00")
  (func (export "passed") (param $case i32) (result i32)
    (local $fd i32) (local $bytes i32)
    i32.const 181000 i32.const 0 i32.store
    i32.const 180000 local.get $case i32.const 64 i32.mul i32.add
    i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd i32.const 181000 i32.const 3 call $read local.set $bytes
    local.get $fd call $close i32.eqz
    local.get $bytes i32.const 2 i32.eq i32.and
    i32.const 181000 i32.load i32.const 0x0a30 i32.eq i32.and))
(assert_return (invoke $upstream "passed" (i32.const 0)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 1)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 2)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 3)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 4)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 5)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 6)) (i32.const 1))
(assert_return (invoke $upstream "passed" (i32.const 7)) (i32.const 1))
