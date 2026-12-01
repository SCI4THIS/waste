;; Global publication order, prior groups, sticky retention, fork and fresh reload.
(module $lookup
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-lookup-legacy-global-order.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-lookup-legacy-global-order-status.txt\00")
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
(assert_return (invoke $lookup "capture") (i32.const 256))
(assert_return (invoke $lookup "status") (i32.const 1))

;; Fresh global group
(assert_return (invoke $lookup "value" (i32.const 0)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 1)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 2)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 3)) (i32.const 11))
(assert_return (invoke $lookup "value" (i32.const 4)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 5)) (i32.const 1))

;; Local-to-global promotion and main namespace
(assert_return (invoke $lookup "value" (i32.const 6)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 7)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 8)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 9)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 10)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 11)) (i32.const 11))
(assert_return (invoke $lookup "value" (i32.const 12)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 13)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 14)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 15)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 16)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 17)) (i32.const 0))

;; Earlier global subtree keeps precedence
(assert_return (invoke $lookup "value" (i32.const 18)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 19)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 20)) (i32.const 101))
(assert_return (invoke $lookup "value" (i32.const 21)) (i32.const 33))
(assert_return (invoke $lookup "value" (i32.const 22)) (i32.const 11))
(assert_return (invoke $lookup "value" (i32.const 23)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 24)) (i32.const 101))
(assert_return (invoke $lookup "value" (i32.const 25)) (i32.const 0))

;; Earlier local sibling acquires group order
(assert_return (invoke $lookup "value" (i32.const 26)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 27)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 28)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 29)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 30)) (i32.const 11))
(assert_return (invoke $lookup "value" (i32.const 31)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 32)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 33)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 34)) (i32.const 1))

;; Earlier unrelated global function and data win
(assert_return (invoke $lookup "value" (i32.const 35)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 36)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 37)) (i32.const 99))
(assert_return (invoke $lookup "value" (i32.const 38)) (i32.const 990))
(assert_return (invoke $lookup "value" (i32.const 39)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 40)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 41)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 42)) (i32.const 99))
(assert_return (invoke $lookup "value" (i32.const 43)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 44)) (i32.const 1))

;; Fresh local reload loses global visibility
(assert_return (invoke $lookup "value" (i32.const 45)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 46)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 47)) (i32.const 0))

;; Fork inherits order; child retirement and new group stay private
(assert_return (invoke $lookup "value" (i32.const 48)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 49)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 50)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 51)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 52)) (i32.const 101))
(assert_return (invoke $lookup "value" (i32.const 53)) (i32.const 33))
(assert_return (invoke $lookup "value" (i32.const 54)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 55)) (i32.const 101))
(assert_return (invoke $lookup "value" (i32.const 56)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 57)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 58)) (i32.const 1))
(assert_return (invoke $lookup "value" (i32.const 59)) (i32.const 100))
(assert_return (invoke $lookup "value" (i32.const 60)) (i32.const 22))
(assert_return (invoke $lookup "value" (i32.const 61)) (i32.const 11))
(assert_return (invoke $lookup "value" (i32.const 62)) (i32.const 0))
(assert_return (invoke $lookup "value" (i32.const 63)) (i32.const 1))
