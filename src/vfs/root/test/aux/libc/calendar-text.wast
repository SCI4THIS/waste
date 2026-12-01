;; Legacy installed provider: date strings, UTC wide formatting and UTF-8.
(module $calendar_legacy
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "ctime_r" (func $ctime (param i32 i32) (result i32)))
  (import "libc" "ctime" (func $scratch (param i32) (result i32)))
  (import "libc" "asctime" (func $asctime (param i32) (result i32)))
  (import "libc" "gmtime_r" (func $gmtime (param i32 i32) (result i32)))
  (import "libc" "strftime" (func $format (param i32 i32 i32 i32) (result i32)))
  (import "libc" "wcsftime" (func $wide (param i32 i32 i32 i32) (result i32)))
  (import "libc" "wcstombs" (func $utf8 (param i32 i32 i32) (result i32)))
  (import "libc" "wcsrtombs" (func $restart (param i32 i32 i32 i32) (result i32)))
  (import "libc" "times" (func $times (param i32) (result i32)))
  (import "libc" "sysconf" (func $sysconf (param i32) (result i32)))
  (import "libc" "__errno_location" (func $errno (result i32)))
  (data (i32.const 180000) "\00\00\00\00\00\00\00\00")
  (data (i32.const 180100) "Thu Jan  1 00:00:00 1970\0a\00")
  (data (i32.const 180150) "Wed Dec 31 23:59:59 1969\0a\00")
  (data (i32.const 180200) "%Z %z\00")
  (data (i32.const 180220) "\25\00\00\00\5a\00\00\00\20\00\00\00\25\00\00\00\7a\00\00\00\00\00\00\00")
  (data (i32.const 180260) "\55\00\00\00\54\00\00\00\43\00\00\00\20\00\00\00\2b\00\00\00\30\00\00\00\30\00\00\00\30\00\00\00\30\00\00\00\00\00\00\00")
  (data (i32.const 180320) "UTC +0000\00")
  (data (i32.const 180340) "\00\f6\01\00\00\00\00\00")
  (data (i32.const 180360) "\00\d8\00\00\00\00\00\00")
  (func $equal (param $left i32) (param $right i32) (param $count i32) (result i32)
    (local $at i32)
    (block $done (loop $again
      local.get $at local.get $count i32.ge_u br_if $done
      local.get $left local.get $at i32.add i32.load8_u
      local.get $right local.get $at i32.add i32.load8_u i32.ne
      if i32.const 0 return end
      local.get $at i32.const 1 i32.add local.set $at br $again))
    i32.const 1)
  (func (export "errno") (result i32) call $errno i32.load)
  (func (export "epoch") (result i32)
    call $errno i32.const 73 i32.store
    i32.const 180000 i64.const 0 i64.store
    i32.const 180000 i32.const 181000 call $ctime i32.const 181000 i32.eq
    i32.const 181000 i32.const 180100 i32.const 26 call $equal i32.and)
  (func (export "negative") (result i32)
    i32.const 180000 i64.const -1 i64.store
    i32.const 180000 i32.const 181000 call $ctime i32.const 181000 i32.eq
    i32.const 181000 i32.const 180150 i32.const 26 call $equal i32.and)
  (func (export "scratch") (result i32)
    (local $held i32)
    i32.const 180000 call $scratch local.set $held
    i32.const 180000 i32.const 182000 call $gmtime drop
    i32.const 182000 call $asctime local.get $held i32.eq
    local.get $held i32.const 180150 i32.const 26 call $equal i32.and)
  (func (export "overflow") (result i32)
    i32.const 181000 i32.const 90 i32.const 28 memory.fill
    i32.const 180000 i64.const 9223372036854775807 i64.store
    i32.const 180000 i32.const 181001 call $ctime i32.eqz
    i32.const 181000 i32.load i32.const 0x5a5a5a5a i32.eq i32.and
    i32.const 181024 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "zone") (result i32)
    i32.const 181000 i32.const 10 i32.const 180200 i32.const 182000 call $format)
  (func (export "wide") (result i32)
    i32.const 183000 i32.const 10 i32.const 180220 i32.const 182000 call $wide i32.const 9 i32.eq
    i32.const 183000 i32.const 180260 i32.const 40 call $equal i32.and)
  (func (export "wide-zero") (result i32)
    i32.const 184000 i32.const 90 i32.const 4 memory.fill
    i32.const 184000 i32.const 0 i32.const 180220 i32.const 182000 call $wide i32.eqz
    i32.const 184000 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "utf8") (result i32)
    i32.const 181000 i32.const 183000 i32.const 10 call $utf8 i32.const 9 i32.eq
    i32.const 181000 i32.const 180320 i32.const 10 call $equal i32.and)
  (func (export "utf8-boundary") (result i32)
    i32.const 184000 i32.const 90 i32.const 8 memory.fill
    i32.const 184001 i32.const 180340 i32.const 3 call $utf8 i32.eqz
    i32.const 184000 i32.load i32.const 0x5a5a5a5a i32.eq i32.and
    i32.const 184004 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "length-query") (result i32)
    i32.const 185000 i32.const 180340 i32.store
    i32.const 0 i32.const 185000 i32.const 0 i32.const 0 call $restart i32.const 4 i32.eq
    i32.const 185000 i32.load i32.const 180340 i32.eq i32.and)
  (func (export "invalid-wide") (result i32)
    i32.const 184000 i32.const 180360 i32.const 8 call $utf8)
  (func (export "cpu-unavailable") (result i32)
    i32.const 184000 i32.const 90 i32.const 16 memory.fill
    i32.const 184000 call $times i32.const -1 i32.eq
    i32.const 184000 i32.load i32.const 0x5a5a5a5a i32.eq i32.and
    i32.const 184012 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "tick-query") (result i32) i32.const 2 call $sysconf))
(assert_return (invoke $calendar_legacy "epoch") (i32.const 1))
(assert_return (invoke $calendar_legacy "errno") (i32.const 73))
(assert_return (invoke $calendar_legacy "negative") (i32.const 1))
(assert_return (invoke $calendar_legacy "scratch") (i32.const 1))
(assert_return (invoke $calendar_legacy "overflow") (i32.const 1))
(assert_return (invoke $calendar_legacy "errno") (i32.const 75))
(assert_return (invoke $calendar_legacy "zone") (i32.const 9))
(assert_return (invoke $calendar_legacy "wide") (i32.const 1))
(assert_return (invoke $calendar_legacy "wide-zero") (i32.const 1))
(assert_return (invoke $calendar_legacy "utf8") (i32.const 1))
(assert_return (invoke $calendar_legacy "utf8-boundary") (i32.const 1))
(assert_return (invoke $calendar_legacy "length-query") (i32.const 1))
(assert_return (invoke $calendar_legacy "invalid-wide") (i32.const -1))
(assert_return (invoke $calendar_legacy "errno") (i32.const 84))
(assert_return (invoke $calendar_legacy "cpu-unavailable") (i32.const 1))
(assert_return (invoke $calendar_legacy "errno") (i32.const 38))
(assert_return (invoke $calendar_legacy "tick-query") (i32.const -1))
(assert_return (invoke $calendar_legacy "errno") (i32.const 38))
