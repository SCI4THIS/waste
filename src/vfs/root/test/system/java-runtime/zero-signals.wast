;; Actual Zero signal queue and guest pthread/semaphore/signal ABI.
(module $zero_signals
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-signals.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-signals-status.txt\00")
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
(assert_return (invoke $zero_signals "capture") (i32.const 400))
(assert_return (invoke $zero_signals "status") (i32.const 1))
;; notify before initialization.
(assert_return (invoke $zero_signals "value" (i32.const 0)) (i32.const -22))
;; take before initialization.
(assert_return (invoke $zero_signals "value" (i32.const 1)) (i32.const -22))
;; install caller SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 2)) (i32.const 0))
;; install caller SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 3)) (i32.const 0))
;; reduced-signal configuration.
(assert_return (invoke $zero_signals "value" (i32.const 4)) (i32.const 0))
;; caller SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 5)) (i32.const 0))
;; caller handler receives SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 6)) (i32.const 3))
;; caller SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 7)) (i32.const 0))
;; caller handler receives SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 8)) (i32.const 13))
;; reduced configuration preserves SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 9)) (i32.const 1))
;; normal configuration.
(assert_return (invoke $zero_signals "value" (i32.const 10)) (i32.const 0))
;; preserve custom SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 11)) (i32.const 1))
;; early SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 12)) (i32.const 0))
;; dispatch early SIGQUIT.
(assert_return (invoke $zero_signals "value" (i32.const 13)) (i32.const 3))
;; repeat initialization.
(assert_return (invoke $zero_signals "value" (i32.const 14)) (i32.const 0))
;; first SIGUSR1 occurrence.
(assert_return (invoke $zero_signals "value" (i32.const 15)) (i32.const 0))
;; second SIGUSR1 occurrence.
(assert_return (invoke $zero_signals "value" (i32.const 16)) (i32.const 0))
;; SIGUSR2 occurrence.
(assert_return (invoke $zero_signals "value" (i32.const 17)) (i32.const 0))
;; repeat configuration.
(assert_return (invoke $zero_signals "value" (i32.const 18)) (i32.const 0))
;; first retained SIGUSR1.
(assert_return (invoke $zero_signals "value" (i32.const 19)) (i32.const 10))
;; second retained SIGUSR1.
(assert_return (invoke $zero_signals "value" (i32.const 20)) (i32.const 10))
;; retained SIGUSR2.
(assert_return (invoke $zero_signals "value" (i32.const 21)) (i32.const 12))
;; restore default SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 22)) (i32.const 0))
;; configure default SIGPIPE.
(assert_return (invoke $zero_signals "value" (i32.const 23)) (i32.const 0))
;; default SIGPIPE becomes ignored.
(assert_return (invoke $zero_signals "value" (i32.const 24)) (i32.const 1))
;; ignored SIGPIPE survives.
(assert_return (invoke $zero_signals "value" (i32.const 25)) (i32.const 0))
;; install Java SIGUSR1 handler.
(assert_return (invoke $zero_signals "value" (i32.const 26)) (i32.const 1))
;; signal handler preserves errno.
(assert_return (invoke $zero_signals "value" (i32.const 27)) (i32.const 69))
;; handler queues SIGUSR1.
(assert_return (invoke $zero_signals "value" (i32.const 28)) (i32.const 10))
;; dispatch preserves errno.
(assert_return (invoke $zero_signals "value" (i32.const 29)) (i32.const 69))
;; reject signal zero.
(assert_return (invoke $zero_signals "value" (i32.const 30)) (i32.const -22))
;; reject beyond pseudo-exit.
(assert_return (invoke $zero_signals "value" (i32.const 31)) (i32.const -22))
;; reject invalid handler target.
(assert_return (invoke $zero_signals "value" (i32.const 32)) (i32.const 1))
;; reject invalid disposition query.
(assert_return (invoke $zero_signals "value" (i32.const 33)) (i32.const -22))
;; ignore SIGHUP.
(assert_return (invoke $zero_signals "value" (i32.const 34)) (i32.const 0))
;; install full-width mask.
(assert_return (invoke $zero_signals "value" (i32.const 35)) (i32.const 0))
;; worker mask.
(assert_return (invoke $zero_signals "value" (i32.const 36)) (i32.const 0))
;; saved caller mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 37)) (i32.const 16903))
;; saved caller mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 38)) (i32.const 1))
;; saved caller mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 39)) (i32.const 1))
;; saved caller mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 40)) (i32.const 0x80000000))
;; read worker mask.
(assert_return (invoke $zero_signals "value" (i32.const 41)) (i32.const 0))
;; worker mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 42)) (i32.const 517))
;; worker mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 43)) (i32.const 1))
;; worker mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 44)) (i32.const 1))
;; worker mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 45)) (i32.const 0x80000000))
;; VM thread mask.
(assert_return (invoke $zero_signals "value" (i32.const 46)) (i32.const 0))
;; saved worker mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 47)) (i32.const 517))
;; saved worker mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 48)) (i32.const 1))
;; saved worker mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 49)) (i32.const 1))
;; saved worker mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 50)) (i32.const 0x80000000))
;; read VM mask.
(assert_return (invoke $zero_signals "value" (i32.const 51)) (i32.const 0))
;; VM mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 52)) (i32.const 513))
;; VM mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 53)) (i32.const 1))
;; VM mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 54)) (i32.const 1))
;; VM mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 55)) (i32.const 0x80000000))
;; reduced thread mask.
(assert_return (invoke $zero_signals "value" (i32.const 56)) (i32.const 0))
;; saved reduced mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 57)) (i32.const 513))
;; saved reduced mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 58)) (i32.const 1))
;; saved reduced mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 59)) (i32.const 1))
;; saved reduced mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 60)) (i32.const 0x80000000))
;; read reduced mask.
(assert_return (invoke $zero_signals "value" (i32.const 61)) (i32.const 0))
;; unchanged reduced mask word 0.
(assert_return (invoke $zero_signals "value" (i32.const 62)) (i32.const 513))
;; unchanged reduced mask word 1.
(assert_return (invoke $zero_signals "value" (i32.const 63)) (i32.const 1))
;; unchanged reduced mask word 2.
(assert_return (invoke $zero_signals "value" (i32.const 64)) (i32.const 1))
;; unchanged reduced mask word 3.
(assert_return (invoke $zero_signals "value" (i32.const 65)) (i32.const 0x80000000))
;; restore empty mask.
(assert_return (invoke $zero_signals "value" (i32.const 66)) (i32.const 0))
;; block SIGUSR1.
(assert_return (invoke $zero_signals "value" (i32.const 67)) (i32.const 0))
;; queue blocked signal.
(assert_return (invoke $zero_signals "value" (i32.const 68)) (i32.const 0))
;; read pending set.
(assert_return (invoke $zero_signals "value" (i32.const 69)) (i32.const 0))
;; SIGUSR1 remains pending.
(assert_return (invoke $zero_signals "value" (i32.const 70)) (i32.const 1))
;; accept pending signal.
(assert_return (invoke $zero_signals "value" (i32.const 71)) (i32.const 0))
;; sigwait owns signal.
(assert_return (invoke $zero_signals "value" (i32.const 72)) (i32.const 10))
;; unblock accepted signal.
(assert_return (invoke $zero_signals "value" (i32.const 73)) (i32.const 0))
;; queue SIGUSR2 sentinel.
(assert_return (invoke $zero_signals "value" (i32.const 74)) (i32.const 0))
;; sigwait did not duplicate SIGUSR1.
(assert_return (invoke $zero_signals "value" (i32.const 75)) (i32.const 12))
;; create producer 0.
(assert_return (invoke $zero_signals "value" (i32.const 76)) (i32.const 0))
;; create producer 1.
(assert_return (invoke $zero_signals "value" (i32.const 77)) (i32.const 0))
;; create producer 2.
(assert_return (invoke $zero_signals "value" (i32.const 78)) (i32.const 0))
;; create producer 3.
(assert_return (invoke $zero_signals "value" (i32.const 79)) (i32.const 0))
;; join producer 0.
(assert_return (invoke $zero_signals "value" (i32.const 80)) (i32.const 0))
;; join producer 1.
(assert_return (invoke $zero_signals "value" (i32.const 81)) (i32.const 0))
;; join producer 2.
(assert_return (invoke $zero_signals "value" (i32.const 82)) (i32.const 0))
;; join producer 3.
(assert_return (invoke $zero_signals "value" (i32.const 83)) (i32.const 0))
;; all occurrences from producer 0.
(assert_return (invoke $zero_signals "value" (i32.const 84)) (i32.const 32))
;; all occurrences from producer 1.
(assert_return (invoke $zero_signals "value" (i32.const 85)) (i32.const 32))
;; all occurrences from producer 2.
(assert_return (invoke $zero_signals "value" (i32.const 86)) (i32.const 32))
;; all occurrences from producer 3.
(assert_return (invoke $zero_signals "value" (i32.const 87)) (i32.const 32))
;; no unexpected notifications.
(assert_return (invoke $zero_signals "value" (i32.const 88)) (i32.const 0))
;; no producer errors.
(assert_return (invoke $zero_signals "value" (i32.const 89)) (i32.const 0))
;; install unrelated caught SIGALRM.
(assert_return (invoke $zero_signals "value" (i32.const 90)) (i32.const 0))
;; install Java SIGUSR2 handler.
(assert_return (invoke $zero_signals "value" (i32.const 91)) (i32.const 1))
;; create signal sender.
(assert_return (invoke $zero_signals "value" (i32.const 92)) (i32.const 0))
;; take receives directed SIGUSR2.
(assert_return (invoke $zero_signals "value" (i32.const 93)) (i32.const 12))
;; wait preserves errno.
(assert_return (invoke $zero_signals "value" (i32.const 94)) (i32.const 71))
;; join signal sender.
(assert_return (invoke $zero_signals "value" (i32.const 95)) (i32.const 0))
;; unrelated SIGALRM handler ran.
(assert_return (invoke $zero_signals "value" (i32.const 96)) (i32.const 14))
;; no sender errors.
(assert_return (invoke $zero_signals "value" (i32.const 97)) (i32.const 0))
;; queue dispatcher exit.
(assert_return (invoke $zero_signals "value" (i32.const 98)) (i32.const 0))
;; receive dispatcher exit.
(assert_return (invoke $zero_signals "value" (i32.const 99)) (i32.const 129))
