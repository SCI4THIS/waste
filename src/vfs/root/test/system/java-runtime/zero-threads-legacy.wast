;; Public stack metadata query and profile boundaries.
(module $threads-legacy
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-threads-legacy.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-threads-legacy-status.txt\00")
  (func $capture (param $path i32) (param $out i32) (param $count i32) (result i32)
    (local $fd i32) (local $bytes i32)
    local.get $path i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd local.get $out local.get $count call $read local.set $bytes
    local.get $fd call $close drop local.get $bytes)
  (func (export "capture") (result i32) i32.const 180000 i32.const 182000 i32.const 1024 call $capture)
  (func (export "status") (result i32)
    i32.const 181000 i32.const 190000 i32.const 8 call $capture i32.const 2 i32.eq
    i32.const 190000 i32.load16_u i32.const 0x0a30 i32.eq i32.and)
  (func (export "value") (param $index i32) (result i32)
    i32.const 182000 local.get $index i32.const 4 i32.mul i32.add i32.load))
(assert_return (invoke $threads-legacy "capture") (i32.const 8))
(assert_return (invoke $threads-legacy "status") (i32.const 1))
(assert_return (invoke $threads-legacy "value" (i32.const 0)) (i32.const -38))
(assert_return (invoke $threads-legacy "value" (i32.const 1)) (i32.const 1))
