;; Legacy calendar and fixed-locale state; run in Bash's installed libc.
(module $calendar
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "gmtime_r" (func $gmtime (param i32 i32) (result i32)))
  (import "libc" "mktime" (func $mktime (param i32) (result i64)))
  (import "libc" "__errno_location" (func $errno (result i32)))
  (import "libc" "setlocale" (func $locale (param i32 i32) (result i32)))
  (import "libc" "localeconv" (func $record (result i32)))
  (import "libc" "nl_langinfo" (func $info (param i32) (result i32)))
  (import "libc" "textdomain" (func $domain (param i32) (result i32)))
  (import "libc" "waste_allocator_init" (func $init (param i32) (result i32)))
  (data (i32.const 180128) "copied\00")
  (func (export "convert") (param i64) (result i32)
    i32.const 180000 local.get 0 i64.store
    i32.const 180000 i32.const 180032 call $gmtime i32.const 180032 i32.eq)
  (func (export "field") (param i32) (result i32)
    i32.const 180032 local.get 0 i32.const 4 i32.mul i32.add i32.load)
  (func (export "normalize") (result i64)
    i32.const 180032 i32.const -1 i32.store
    i32.const 180036 i32.const 61 i32.store
    i32.const 180040 i32.const -1 i32.store
    i32.const 180044 i32.const 30 i32.store
    i32.const 180048 i32.const 13 i32.store
    i32.const 180052 i32.const 123 i32.store
    i32.const 180032 call $mktime)
  (func (export "overflow-unchanged") (result i32)
    i32.const 180032 i32.const 90 i32.const 36 memory.fill
    i32.const 180000 i64.const 9223372036854775807 i64.store
    i32.const 180000 i32.const 180032 call $gmtime i32.eqz
    i32.const 180032 i32.load i32.const 0x5a5a5a5a i32.eq i32.and
    i32.const 180064 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "errno") (result i32) call $errno i32.load)
  (func (export "fixed-state") (result i32)
    i32.const 0 i32.const 0 call $locale i32.eqz i32.eqz
    call $record i32.load i32.load8_u i32.const 46 i32.eq i32.and
    i32.const 1 call $info i32.load i32.const 0x2d465455 i32.eq i32.and
    i32.const 9 call $info i32.load8_u i32.const 74 i32.eq i32.and)
  (func (export "domain-copy") (result i32)
    (local $copied i32)
    i32.const 180128 call $domain local.set $copied
    i32.const 180128 i32.const 33 i32.store8
    local.get $copied i32.load8_u i32.const 99 i32.eq
    i32.const 0 call $domain local.get $copied i32.eq i32.and)
  (func (export "bootstrap-reset") (result i32)
    i32.const 220000 call $init drop
    i32.const 0 call $domain i32.load i32.const 0x7373656d i32.eq))
(assert_return (invoke $calendar "convert" (i64.const 0)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 3)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 5)) (i32.const 70))
(assert_return (invoke $calendar "field" (i32.const 6)) (i32.const 4))
(assert_return (invoke $calendar "convert" (i64.const -1)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 0)) (i32.const 59))
(assert_return (invoke $calendar "field" (i32.const 3)) (i32.const 31))
(assert_return (invoke $calendar "field" (i32.const 4)) (i32.const 11))
(assert_return (invoke $calendar "field" (i32.const 5)) (i32.const 69))
(assert_return (invoke $calendar "convert" (i64.const 951782400)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 3)) (i32.const 29))
(assert_return (invoke $calendar "field" (i32.const 7)) (i32.const 59))
(assert_return (invoke $calendar "convert" (i64.const -2203891200)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 3)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 4)) (i32.const 2))
(assert_return (invoke $calendar "normalize") (i64.const 1709251259))
(assert_return (invoke $calendar "field" (i32.const 0)) (i32.const 59))
(assert_return (invoke $calendar "field" (i32.const 3)) (i32.const 1))
(assert_return (invoke $calendar "field" (i32.const 5)) (i32.const 124))
(assert_return (invoke $calendar "field" (i32.const 7)) (i32.const 60))
(assert_return (invoke $calendar "overflow-unchanged") (i32.const 1))
(assert_return (invoke $calendar "errno") (i32.const 75))
(assert_return (invoke $calendar "fixed-state") (i32.const 1))
(assert_return (invoke $calendar "domain-copy") (i32.const 1))
(assert_return (invoke $calendar "bootstrap-reset") (i32.const 1))
(assert_return (invoke $calendar "fixed-state") (i32.const 1))
