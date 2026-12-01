;; Actual public OS identity ABI and concurrent hostname-copy observations.
(module $system
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-system.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-system-status.txt\00")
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
(assert_return (invoke $system "capture") (i32.const 268))
(assert_return (invoke $system "status") (i32.const 1))
;; utsname size.
(assert_return (invoke $system "value" (i32.const 0)) (i32.const 1280))
;; field capacity.
(assert_return (invoke $system "value" (i32.const 1)) (i32.const 256))
;; nodename offset.
(assert_return (invoke $system "value" (i32.const 2)) (i32.const 256))
;; release offset.
(assert_return (invoke $system "value" (i32.const 3)) (i32.const 512))
;; version offset.
(assert_return (invoke $system "value" (i32.const 4)) (i32.const 768))
;; machine offset.
(assert_return (invoke $system "value" (i32.const 5)) (i32.const 1024))
;; default uname.
(assert_return (invoke $system "value" (i32.const 6)) (i32.const 0))
;; success errno.
(assert_return (invoke $system "value" (i32.const 7)) (i32.const 71))
;; left canary.
(assert_return (invoke $system "value" (i32.const 8)) (i32.const 1515870810))
;; right canary.
(assert_return (invoke $system "value" (i32.const 9)) (i32.const 1515870810))
;; all field tails initialized.
(assert_return (invoke $system "value" (i32.const 10)) (i32.const 1))
;; guest system word 0.
(assert_return (invoke $system "value" (i32.const 11)) (i32.const 1414742359))
;; guest system word 1.
(assert_return (invoke $system "value" (i32.const 12)) (i32.const 69))
;; default guest hostname word 0.
(assert_return (invoke $system "value" (i32.const 13)) (i32.const 1953718647))
;; default guest hostname word 1.
(assert_return (invoke $system "value" (i32.const 14)) (i32.const 101))
;; guest release word 0.
(assert_return (invoke $system "value" (i32.const 15)) (i32.const 1702258020))
;; guest release word 1.
(assert_return (invoke $system "value" (i32.const 16)) (i32.const 1836085100))
;; guest release word 2.
(assert_return (invoke $system "value" (i32.const 17)) (i32.const 7630437))
;; guest version word 0.
(assert_return (invoke $system "value" (i32.const 18)) (i32.const 1414742359))
;; guest version word 1.
(assert_return (invoke $system "value" (i32.const 19)) (i32.const 1969692741))
;; guest version word 2.
(assert_return (invoke $system "value" (i32.const 20)) (i32.const 544502629))
;; guest version word 3.
(assert_return (invoke $system "value" (i32.const 21)) (i32.const 1953396082))
;; guest version word 4.
(assert_return (invoke $system "value" (i32.const 22)) (i32.const 6647145))
;; guest architecture word 0.
(assert_return (invoke $system "value" (i32.const 23)) (i32.const 1836278135))
;; guest architecture word 1.
(assert_return (invoke $system "value" (i32.const 24)) (i32.const 12851))
;; null output fails.
(assert_return (invoke $system "value" (i32.const 25)) (i32.const 4294967295))
;; null output errno.
(assert_return (invoke $system "value" (i32.const 26)) (i32.const 14))
;; copied hostname query.
(assert_return (invoke $system "value" (i32.const 27)) (i32.const 0))
;; hostname input retained word 0.
(assert_return (invoke $system "value" (i32.const 28)) (i32.const 1768976227))
;; hostname input retained word 1.
(assert_return (invoke $system "value" (i32.const 29)) (i32.const 1848468581))
;; hostname input retained word 2.
(assert_return (invoke $system "value" (i32.const 30)) (i32.const 6647137))
;; maximum hostname.
(assert_return (invoke $system "value" (i32.const 31)) (i32.const 0))
;; maximum hostname length.
(assert_return (invoke $system "value" (i32.const 32)) (i32.const 255))
;; maximum hostname terminator.
(assert_return (invoke $system "value" (i32.const 33)) (i32.const 0))
;; maximum hostname bytes.
(assert_return (invoke $system "value" (i32.const 34)) (i32.const 1))
;; oversized hostname fails.
(assert_return (invoke $system "value" (i32.const 35)) (i32.const 4294967295))
;; oversized hostname errno.
(assert_return (invoke $system "value" (i32.const 36)) (i32.const 36))
;; oversized hostname preserves caller.
(assert_return (invoke $system "value" (i32.const 37)) (i32.const 1))
;; unavailable hostname fails.
(assert_return (invoke $system "value" (i32.const 38)) (i32.const 4294967295))
;; unavailable hostname errno.
(assert_return (invoke $system "value" (i32.const 39)) (i32.const 22))
;; unavailable hostname preserves caller.
(assert_return (invoke $system "value" (i32.const 40)) (i32.const 1))
;; create writer.
(assert_return (invoke $system "value" (i32.const 41)) (i32.const 0))
;; create reader one.
(assert_return (invoke $system "value" (i32.const 42)) (i32.const 0))
;; create reader two.
(assert_return (invoke $system "value" (i32.const 43)) (i32.const 0))
;; main snapshots.
(assert_return (invoke $system "value" (i32.const 44)) (i32.const 32))
;; main torn snapshots.
(assert_return (invoke $system "value" (i32.const 45)) (i32.const 0))
;; join reader one.
(assert_return (invoke $system "value" (i32.const 46)) (i32.const 0))
;; join reader two.
(assert_return (invoke $system "value" (i32.const 47)) (i32.const 0))
;; join writer.
(assert_return (invoke $system "value" (i32.const 48)) (i32.const 0))
;; peer snapshots.
(assert_return (invoke $system "value" (i32.const 49)) (i32.const 64))
;; peer torn snapshots.
(assert_return (invoke $system "value" (i32.const 50)) (i32.const 0))
;; writer errors.
(assert_return (invoke $system "value" (i32.const 51)) (i32.const 0))
;; final hostname query.
(assert_return (invoke $system "value" (i32.const 52)) (i32.const 0))
;; final configured hostname word 0.
(assert_return (invoke $system "value" (i32.const 53)) (i32.const 1635018082))
;; final configured hostname word 1.
(assert_return (invoke $system "value" (i32.const 54)) (i32.const 842084397))
;; final configured hostname word 2.
(assert_return (invoke $system "value" (i32.const 55)) (i32.const 909456435))
;; final configured hostname word 3.
(assert_return (invoke $system "value" (i32.const 56)) (i32.const 758724663))
;; final configured hostname word 4.
(assert_return (invoke $system "value" (i32.const 57)) (i32.const 1145258561))
;; final configured hostname word 5.
(assert_return (invoke $system "value" (i32.const 58)) (i32.const 1212630597))
;; final configured hostname word 6.
(assert_return (invoke $system "value" (i32.const 59)) (i32.const 1280002633))
;; final configured hostname word 7.
(assert_return (invoke $system "value" (i32.const 60)) (i32.const 1347374669))
;; final configured hostname word 8.
(assert_return (invoke $system "value" (i32.const 61)) (i32.const 1414746705))
;; final configured hostname word 9.
(assert_return (invoke $system "value" (i32.const 62)) (i32.const 1482118741))
;; final configured hostname word 10.
(assert_return (invoke $system "value" (i32.const 63)) (i32.const 23129))
;; restore hostname query.
(assert_return (invoke $system "value" (i32.const 64)) (i32.const 0))
;; restored hostname word 0.
(assert_return (invoke $system "value" (i32.const 65)) (i32.const 1953718647))
;; restored query errno.
(assert_return (invoke $system "value" (i32.const 66)) (i32.const 73))
