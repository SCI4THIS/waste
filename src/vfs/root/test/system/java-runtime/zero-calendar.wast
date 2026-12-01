;; Compiled public C++ calendar/UTF-8/TLS ABI observations.
(module $calendar_text
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-zero-calendar.bin\00")
  (data (i32.const 181000) "/tmp/java-zero-calendar-status.txt\00")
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
(assert_return (invoke $calendar_text "capture") (i32.const 460))
(assert_return (invoke $calendar_text "status") (i32.const 1))
;; tm ABI.
(assert_return (invoke $calendar_text "value" (i32.const 0)) (i32.const 36))
;; clock_t ABI.
(assert_return (invoke $calendar_text "value" (i32.const 1)) (i32.const 4))
;; tms ABI.
(assert_return (invoke $calendar_text "value" (i32.const 2)) (i32.const 16))
;; UTF-8 MB_CUR_MAX.
(assert_return (invoke $calendar_text "value" (i32.const 3)) (i32.const 4))
;; ctime_r destination.
(assert_return (invoke $calendar_text "value" (i32.const 4)) (i32.const 1))
;; ctime_r errno.
(assert_return (invoke $calendar_text "value" (i32.const 5)) (i32.const 77))
;; guarded negative epoch word 0.
(assert_return (invoke $calendar_text "value" (i32.const 6)) (i32.const 1684363098))
;; guarded negative epoch word 1.
(assert_return (invoke $calendar_text "value" (i32.const 7)) (i32.const 1667580960))
;; guarded negative epoch word 2.
(assert_return (invoke $calendar_text "value" (i32.const 8)) (i32.const 540095264))
;; guarded negative epoch word 3.
(assert_return (invoke $calendar_text "value" (i32.const 9)) (i32.const 893006642))
;; guarded negative epoch word 4.
(assert_return (invoke $calendar_text "value" (i32.const 10)) (i32.const 959789625))
;; guarded negative epoch word 5.
(assert_return (invoke $calendar_text "value" (i32.const 11)) (i32.const 909717792))
;; guarded negative epoch word 6.
(assert_return (invoke $calendar_text "value" (i32.const 12)) (i32.const 1509952057))
;; ctime scratch exists.
(assert_return (invoke $calendar_text "value" (i32.const 13)) (i32.const 1))
;; asctime and ctime share calling-thread storage.
(assert_return (invoke $calendar_text "value" (i32.const 14)) (i32.const 1))
;; reentrant call preserves scratch.
(assert_return (invoke $calendar_text "value" (i32.const 15)) (i32.const 1))
;; ctime overflow fails.
(assert_return (invoke $calendar_text "value" (i32.const 16)) (i32.const 1))
;; ctime overflow errno.
(assert_return (invoke $calendar_text "value" (i32.const 17)) (i32.const 75))
;; ctime overflow unchanged.
(assert_return (invoke $calendar_text "value" (i32.const 18)) (i32.const 1))
;; invalid weekday fails.
(assert_return (invoke $calendar_text "value" (i32.const 19)) (i32.const 1))
;; invalid weekday errno.
(assert_return (invoke $calendar_text "value" (i32.const 20)) (i32.const 22))
;; invalid weekday unchanged.
(assert_return (invoke $calendar_text "value" (i32.const 21)) (i32.const 1))
;; extreme positive year fails.
(assert_return (invoke $calendar_text "value" (i32.const 22)) (i32.const 1))
;; positive year overflow errno.
(assert_return (invoke $calendar_text "value" (i32.const 23)) (i32.const 75))
;; extreme negative year fails.
(assert_return (invoke $calendar_text "value" (i32.const 24)) (i32.const 1))
;; negative year overflow errno.
(assert_return (invoke $calendar_text "value" (i32.const 25)) (i32.const 75))
;; null timer fails.
(assert_return (invoke $calendar_text "value" (i32.const 26)) (i32.const 1))
;; null timer errno.
(assert_return (invoke $calendar_text "value" (i32.const 27)) (i32.const 14))
;; null result fails.
(assert_return (invoke $calendar_text "value" (i32.const 28)) (i32.const 1))
;; null result errno.
(assert_return (invoke $calendar_text "value" (i32.const 29)) (i32.const 14))
;; UTC zone format.
(assert_return (invoke $calendar_text "value" (i32.const 30)) (i32.const 9))
;; UTC zone word 0.
(assert_return (invoke $calendar_text "value" (i32.const 31)) (i32.const 541283413))
;; UTC zone word 1.
(assert_return (invoke $calendar_text "value" (i32.const 32)) (i32.const 808464427))
;; UTC zone word 2.
(assert_return (invoke $calendar_text "value" (i32.const 33)) (i32.const 48))
;; wide calendar length.
(assert_return (invoke $calendar_text "value" (i32.const 34)) (i32.const 31))
;; UTF-8 calendar length.
(assert_return (invoke $calendar_text "value" (i32.const 35)) (i32.const 32))
;; wide literal round trip word 0.
(assert_return (invoke $calendar_text "value" (i32.const 36)) (i32.const 824228814))
;; wide literal round trip word 1.
(assert_return (invoke $calendar_text "value" (i32.const 37)) (i32.const 758724153))
;; wide literal round trip word 2.
(assert_return (invoke $calendar_text "value" (i32.const 38)) (i32.const 858599985))
;; wide literal round trip word 3.
(assert_return (invoke $calendar_text "value" (i32.const 39)) (i32.const 858923057))
;; wide literal round trip word 4.
(assert_return (invoke $calendar_text "value" (i32.const 40)) (i32.const 976827706))
;; wide literal round trip word 5.
(assert_return (invoke $calendar_text "value" (i32.const 41)) (i32.const 1428175157))
;; wide literal round trip word 6.
(assert_return (invoke $calendar_text "value" (i32.const 42)) (i32.const 723534676))
;; wide literal round trip word 7.
(assert_return (invoke $calendar_text "value" (i32.const 43)) (i32.const 808464432))
;; wide literal round trip word 8.
(assert_return (invoke $calendar_text "value" (i32.const 44)) (i32.const 0))
;; wide literal round trip word 9.
(assert_return (invoke $calendar_text "value" (i32.const 45)) (i32.const 0))
;; wide literal retained.
(assert_return (invoke $calendar_text "value" (i32.const 46)) (i32.const 955))
;; wide success errno.
(assert_return (invoke $calendar_text "value" (i32.const 47)) (i32.const 77))
;; zero capacity.
(assert_return (invoke $calendar_text "value" (i32.const 48)) (i32.const 0))
;; zero capacity unchanged.
(assert_return (invoke $calendar_text "value" (i32.const 49)) (i32.const 1))
;; exact wide capacity.
(assert_return (invoke $calendar_text "value" (i32.const 50)) (i32.const 31))
;; insufficient wide capacity.
(assert_return (invoke $calendar_text "value" (i32.const 51)) (i32.const 0))
;; wide canaries.
(assert_return (invoke $calendar_text "value" (i32.const 52)) (i32.const 1))
;; dangling wide percent.
(assert_return (invoke $calendar_text "value" (i32.const 53)) (i32.const 0))
;; dangling narrow percent.
(assert_return (invoke $calendar_text "value" (i32.const 54)) (i32.const 0))
;; invalid month.
(assert_return (invoke $calendar_text "value" (i32.const 55)) (i32.const 0))
;; invalid month errno.
(assert_return (invoke $calendar_text "value" (i32.const 56)) (i32.const 22))
;; invalid weekday wide.
(assert_return (invoke $calendar_text "value" (i32.const 57)) (i32.const 0))
;; invalid weekday wide errno.
(assert_return (invoke $calendar_text "value" (i32.const 58)) (i32.const 22))
;; extended year length.
(assert_return (invoke $calendar_text "value" (i32.const 59)) (i32.const 10))
;; extended year word 0.
(assert_return (invoke $calendar_text "value" (i32.const 60)) (i32.const 926167346))
;; extended year word 1.
(assert_return (invoke $calendar_text "value" (i32.const 61)) (i32.const 892680244))
;; extended year word 2.
(assert_return (invoke $calendar_text "value" (i32.const 62)) (i32.const 14132))
;; extended year word 3.
(assert_return (invoke $calendar_text "value" (i32.const 63)) (i32.const 0))
;; wcstombs length query.
(assert_return (invoke $calendar_text "value" (i32.const 64)) (i32.const 8))
;; length query errno.
(assert_return (invoke $calendar_text "value" (i32.const 65)) (i32.const 77))
;; exact byte capacity.
(assert_return (invoke $calendar_text "value" (i32.const 66)) (i32.const 8))
;; exact UTF-8 capacity word 0.
(assert_return (invoke $calendar_text "value" (i32.const 67)) (i32.const 2195865946))
;; exact UTF-8 capacity word 1.
(assert_return (invoke $calendar_text "value" (i32.const 68)) (i32.const 2560618668))
;; exact UTF-8 capacity word 2.
(assert_return (invoke $calendar_text "value" (i32.const 69)) (i32.const 1515870848))
;; partial conversion count.
(assert_return (invoke $calendar_text "value" (i32.const 70)) (i32.const 4))
;; no split multibyte character word 0.
(assert_return (invoke $calendar_text "value" (i32.const 71)) (i32.const 2195865946))
;; no split multibyte character word 1.
(assert_return (invoke $calendar_text "value" (i32.const 72)) (i32.const 1515870892))
;; no split multibyte character word 2.
(assert_return (invoke $calendar_text "value" (i32.const 73)) (i32.const 1515870810))
;; zero capacity avoids invalid source load.
(assert_return (invoke $calendar_text "value" (i32.const 74)) (i32.const 0))
;; zero capacity source retained.
(assert_return (invoke $calendar_text "value" (i32.const 75)) (i32.const 1))
;; restartable length query.
(assert_return (invoke $calendar_text "value" (i32.const 76)) (i32.const 8))
;; length query source retained.
(assert_return (invoke $calendar_text "value" (i32.const 77)) (i32.const 1))
;; partial restartable count.
(assert_return (invoke $calendar_text "value" (i32.const 78)) (i32.const 1))
;; partial source advanced.
(assert_return (invoke $calendar_text "value" (i32.const 79)) (i32.const 1))
;; restartable continuation.
(assert_return (invoke $calendar_text "value" (i32.const 80)) (i32.const 7))
;; completed source null.
(assert_return (invoke $calendar_text "value" (i32.const 81)) (i32.const 1))
;; conversion success errno.
(assert_return (invoke $calendar_text "value" (i32.const 82)) (i32.const 77))
;; invalid wide value fails.
(assert_return (invoke $calendar_text "value" (i32.const 83)) (i32.const 4294967295))
;; invalid wide value errno.
(assert_return (invoke $calendar_text "value" (i32.const 84)) (i32.const 84))
;; invalid wide value prefix word 0.
(assert_return (invoke $calendar_text "value" (i32.const 85)) (i32.const 1515864410))
;; invalid wide value prefix word 1.
(assert_return (invoke $calendar_text "value" (i32.const 86)) (i32.const 1515870810))
;; invalid wide value prefix word 2.
(assert_return (invoke $calendar_text "value" (i32.const 87)) (i32.const 1515870810))
;; times unavailable.
(assert_return (invoke $calendar_text "value" (i32.const 88)) (i32.const 4294967295))
;; times errno.
(assert_return (invoke $calendar_text "value" (i32.const 89)) (i32.const 38))
;; times preserves output.
(assert_return (invoke $calendar_text "value" (i32.const 90)) (i32.const 1))
;; CPU tick query unavailable.
(assert_return (invoke $calendar_text "value" (i32.const 91)) (i32.const 4294967295))
;; CPU tick query errno.
(assert_return (invoke $calendar_text "value" (i32.const 92)) (i32.const 38))
;; create worker zero.
(assert_return (invoke $calendar_text "value" (i32.const 93)) (i32.const 0))
;; create worker one.
(assert_return (invoke $calendar_text "value" (i32.const 94)) (i32.const 0))
;; join worker zero.
(assert_return (invoke $calendar_text "value" (i32.const 95)) (i32.const 0))
;; join worker one.
(assert_return (invoke $calendar_text "value" (i32.const 96)) (i32.const 0))
;; thread-local date pointer separation.
(assert_return (invoke $calendar_text "value" (i32.const 97)) (i32.const 1))
;; worker epoch word 0.
(assert_return (invoke $calendar_text "value" (i32.const 98)) (i32.const 544565332))
;; worker epoch word 1.
(assert_return (invoke $calendar_text "value" (i32.const 99)) (i32.const 544104778))
;; worker epoch word 2.
(assert_return (invoke $calendar_text "value" (i32.const 100)) (i32.const 807416096))
;; worker epoch word 3.
(assert_return (invoke $calendar_text "value" (i32.const 101)) (i32.const 808466992))
;; worker epoch word 4.
(assert_return (invoke $calendar_text "value" (i32.const 102)) (i32.const 540028986))
;; worker epoch word 5.
(assert_return (invoke $calendar_text "value" (i32.const 103)) (i32.const 808925489))
;; worker epoch word 6.
(assert_return (invoke $calendar_text "value" (i32.const 104)) (i32.const 10))
;; worker zero reentrant call.
(assert_return (invoke $calendar_text "value" (i32.const 105)) (i32.const 1))
;; worker negative epoch word 0.
(assert_return (invoke $calendar_text "value" (i32.const 106)) (i32.const 543450455))
;; worker negative epoch word 1.
(assert_return (invoke $calendar_text "value" (i32.const 107)) (i32.const 543384900))
;; worker negative epoch word 2.
(assert_return (invoke $calendar_text "value" (i32.const 108)) (i32.const 840970547))
;; worker negative epoch word 3.
(assert_return (invoke $calendar_text "value" (i32.const 109)) (i32.const 959789619))
;; worker negative epoch word 4.
(assert_return (invoke $calendar_text "value" (i32.const 110)) (i32.const 540620090))
;; worker negative epoch word 5.
(assert_return (invoke $calendar_text "value" (i32.const 111)) (i32.const 959854897))
;; worker negative epoch word 6.
(assert_return (invoke $calendar_text "value" (i32.const 112)) (i32.const 10))
;; worker one reentrant call.
(assert_return (invoke $calendar_text "value" (i32.const 113)) (i32.const 1))
;; UTF-8 compile-time maximum agrees with runtime MB_CUR_MAX.
(assert_return (invoke $calendar_text "value" (i32.const 114)) (i32.const 4))
