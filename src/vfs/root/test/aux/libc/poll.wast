;; poll uses the shared descriptor readiness path and reports pipe bytes.
(module $poll
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "pipe" (func $pipe (param i32) (result i32)))
  (import "libc" "poll" (func $poll (param i32 i32 i32) (result i32)))
  (import "env" "write" (func $write (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "x")
  (func (export "run") (result i32)
    (local $ready i32)
    i32.const 181000 call $pipe drop
    ;; pollfd { fd, POLLIN, revents }
    i32.const 181100 i32.const 181000 i32.load i32.store
    i32.const 181100 i32.const 1 i32.store16 offset=4
    i32.const 181100 i32.const 0 i32.store16 offset=6
    i32.const 181100 i32.const 1 i32.const 0 call $poll
    if (result i32) i32.const 0 else
      i32.const 181000 i32.load offset=4 i32.const 180000 i32.const 1 call $write i32.const 1 i32.eq
      if (result i32)
        i32.const 181100 i32.const 1 i32.store16 offset=4
        i32.const 181100 i32.const 0 i32.store16 offset=6
        i32.const 181100 i32.const 1 i32.const 0 call $poll local.set $ready
        local.get $ready i32.const 1 i32.eq
        i32.const 181100 i32.load16_u offset=6 i32.const 1 i32.eq i32.and
        i32.const 181000 i32.load i32.const 181200 i32.const 1 call $read i32.const 1 i32.eq i32.and
      else i32.const 0 end
    end
    i32.const 181000 i32.load call $close drop
    i32.const 181000 i32.load offset=4 call $close drop)
  (func (export "zero-timeout") (result i32)
    i32.const 0 i32.const 0 i32.const 0 call $poll))
(assert_return (invoke $poll "run") (i32.const 1))
(assert_return (invoke $poll "zero-timeout") (i32.const 0))
