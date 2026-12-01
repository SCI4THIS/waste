;; The same C source attempts an opposite-profile DSO before its normal calls.
;; compiler-abi.wast independently verifies the surviving provider graph.
(module $profile
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-profile.bin\00")
  (func (export "capture") (result i32)
    (local $fd i32) (local $bytes i32)
    i32.const 180000 i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd i32.const 182000 i32.const 5 call $read local.set $bytes
    local.get $fd call $close drop local.get $bytes)
  (func (export "admitted") (result i32) i32.const 182000 i32.load))
(assert_return (invoke $profile "capture") (i32.const 4))
(assert_return (invoke $profile "admitted") (i32.const 0))
