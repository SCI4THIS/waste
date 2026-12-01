;; Constructor publication, blocking/nested/self dlopen, keys and fatal hooks.
(module $ctor
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-ctor-0.bin\00")
  (data (i32.const 180400) "/tmp/java-ctor-0-status.txt\00")
  (data (i32.const 180064) "/tmp/java-ctor-1.bin\00")
  (data (i32.const 180464) "/tmp/java-ctor-1-status.txt\00")
  (data (i32.const 180128) "/tmp/java-ctor-2.bin\00")
  (data (i32.const 180528) "/tmp/java-ctor-2-status.txt\00")
  (data (i32.const 180192) "/tmp/java-ctor-3.bin\00")
  (data (i32.const 180592) "/tmp/java-ctor-3-status.txt\00")
  (data (i32.const 180256) "/tmp/java-ctor-4.bin\00")
  (data (i32.const 180656) "/tmp/java-ctor-4-status.txt\00")
  (func $capture (param $path i32) (param $out i32) (param $count i32) (result i32)
    (local $fd i32) (local $bytes i32)
    local.get $path i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd local.get $out local.get $count call $read local.set $bytes
    local.get $fd call $close drop local.get $bytes)
  (func (export "capture") (param $case i32) (result i32)
    i32.const 180000 local.get $case i32.const 64 i32.mul i32.add
    i32.const 182000 local.get $case i32.const 128 i32.mul i32.add
    i32.const 125
    i32.const 113 i32.const 13 local.get $case i32.eqz select
    local.get $case i32.const 2 i32.eq select call $capture)
  (func (export "status") (param $case i32) (result i32)
    (local $out i32) (local $bytes i32)
    i32.const 184000 local.get $case i32.const 8 i32.mul i32.add local.tee $out
    i32.const 0 i32.store
    i32.const 180400 local.get $case i32.const 64 i32.mul i32.add
    local.get $out i32.const 8 call $capture local.set $bytes
    local.get $case i32.eqz local.get $case i32.const 2 i32.eq i32.or
    if (result i32)
      local.get $bytes i32.const 2 i32.eq
      local.get $out i32.load i32.const 0x0a30 i32.eq i32.and
    else
      local.get $case i32.const 3 i32.eq
      if (result i32)
        local.get $bytes i32.const 3 i32.eq
        local.get $out i32.load i32.const 0x0a3332 i32.eq i32.and
      else
        local.get $bytes i32.const 4 i32.eq
        local.get $out i32.load i32.const 0x0a373231 i32.eq i32.and
      end
    end)
  (func (export "value") (param $case i32) (param $index i32) (result i32)
    i32.const 182000 local.get $case i32.const 128 i32.mul i32.add
    local.get $index i32.const 4 i32.mul i32.add i32.load))
(assert_return (invoke $ctor "capture" (i32.const 0)) (i32.const 112))
(assert_return (invoke $ctor "status" (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 1)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 2)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 3)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 4)) (i32.const 101))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 5)) (i32.const 202))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 6)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 7)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 8)) (i32.const -1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 9)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 10)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 11)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 12)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 13)) (i32.const -1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 14)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 15)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 16)) (i32.const 4660))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 17)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 18)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 19)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 20)) (i32.const 42))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 21)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 22)) (i32.const 91))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 23)) (i32.const 77))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 24)) (i32.const 71))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 25)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 26)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 0) (i32.const 27)) (i32.const 1))
(assert_return (invoke $ctor "capture" (i32.const 1)) (i32.const 12))
(assert_return (invoke $ctor "status" (i32.const 1)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 1) (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 1) (i32.const 1)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 1) (i32.const 2)) (i32.const 0))
(assert_return (invoke $ctor "capture" (i32.const 2)) (i32.const 124))
(assert_return (invoke $ctor "status" (i32.const 2)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 1)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 2)) (i32.const 0))
;; After the constructor resumes, the full normal path must still complete.
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 3)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 4)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 5)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 6)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 7)) (i32.const 101))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 8)) (i32.const 202))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 9)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 10)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 11)) (i32.const -1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 12)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 13)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 14)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 15)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 16)) (i32.const -1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 17)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 18)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 19)) (i32.const 4660))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 20)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 21)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 22)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 23)) (i32.const 42))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 24)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 25)) (i32.const 91))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 26)) (i32.const 77))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 27)) (i32.const 71))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 28)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 29)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 2) (i32.const 30)) (i32.const 1))
(assert_return (invoke $ctor "capture" (i32.const 3)) (i32.const 12))
(assert_return (invoke $ctor "status" (i32.const 3)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 3) (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 3) (i32.const 1)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 3) (i32.const 2)) (i32.const 0))
(assert_return (invoke $ctor "capture" (i32.const 4)) (i32.const 12))
(assert_return (invoke $ctor "status" (i32.const 4)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 4) (i32.const 0)) (i32.const 1))
(assert_return (invoke $ctor "value" (i32.const 4) (i32.const 1)) (i32.const 0))
(assert_return (invoke $ctor "value" (i32.const 4) (i32.const 2)) (i32.const 0))
