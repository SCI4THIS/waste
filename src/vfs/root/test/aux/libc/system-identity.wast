;; OS identity from installed legacy libc, without host kernel metadata.
(module $identity
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "uname" (func $uname (param i32) (result i32)))
  (import "libc" "waste_identity_set" (func $set (param i32 i32 i32 i32 i32)))
  (import "libc" "strcmp" (func $compare (param i32 i32) (result i32)))
  (import "libc" "strlen" (func $length (param i32) (result i32)))
  (import "libc" "__errno_location" (func $errno (result i32)))
  (data (i32.const 180000) "WASTE\00")
  (data (i32.const 180010) "waste\00")
  (data (i32.const 180020) "development\00")
  (data (i32.const 180040) "WASTE guest runtime\00")
  (data (i32.const 180070) "wasm32\00")
  (data (i32.const 180090) "copied-name\00")
  (func $configure (param $name i32)
    i32.const 0 i32.const 0 i32.const 0 i32.const 0 local.get $name call $set)
  (func (export "errno") (result i32) call $errno i32.load)
  (func (export "default") (result i32)
    call $errno i32.const 71 i32.store
    i32.const 190000 call $uname i32.eqz
    i32.const 190000 i32.const 180000 call $compare i32.eqz i32.and
    i32.const 190256 i32.const 180010 call $compare i32.eqz i32.and
    i32.const 190512 i32.const 180020 call $compare i32.eqz i32.and
    i32.const 190768 i32.const 180040 call $compare i32.eqz i32.and
    i32.const 191024 i32.const 180070 call $compare i32.eqz i32.and)
  (func (export "copy") (result i32)
    i32.const 180090 call $configure
    i32.const 180090 i32.const 33 i32.store8
    i32.const 190000 call $uname i32.eqz
    i32.const 190256 i32.load i32.const 0x69706f63 i32.eq i32.and)
  (func (export "maximum") (result i32)
    i32.const 180500 i32.const 120 i32.const 255 memory.fill
    i32.const 180755 i32.const 0 i32.store8
    i32.const 180500 call $configure
    i32.const 190000 call $uname i32.eqz
    i32.const 190256 call $length i32.const 255 i32.eq i32.and
    i32.const 190511 i32.load8_u i32.eqz i32.and)
  (func $unchanged (result i32)
    i32.const 190000 i32.load i32.const 0x5a5a5a5a i32.eq
    i32.const 191276 i32.load i32.const 0x5a5a5a5a i32.eq i32.and)
  (func (export "oversized") (result i32)
    i32.const 180755 i32.const 120 i32.store8
    i32.const 180756 i32.const 0 i32.store8
    i32.const 180500 call $configure
    i32.const 190000 i32.const 90 i32.const 1280 memory.fill
    i32.const 190000 call $uname i32.const -1 i32.eq
    call $unchanged i32.and)
  (func (export "missing") (result i32)
    i32.const 0 call $configure
    i32.const 190000 call $uname i32.const -1 i32.eq
    call $unchanged i32.and)
  (func (export "null") (result i32) i32.const 0 call $uname)
  (func (export "restore") (result i32)
    i32.const 180010 call $configure
    i32.const 190000 call $uname i32.eqz
    i32.const 190256 i32.const 180010 call $compare i32.eqz i32.and))
(assert_return (invoke $identity "default") (i32.const 1))
(assert_return (invoke $identity "errno") (i32.const 71))
(assert_return (invoke $identity "copy") (i32.const 1))
(assert_return (invoke $identity "maximum") (i32.const 1))
(assert_return (invoke $identity "oversized") (i32.const 1))
(assert_return (invoke $identity "errno") (i32.const 36))
(assert_return (invoke $identity "missing") (i32.const 1))
(assert_return (invoke $identity "errno") (i32.const 22))
(assert_return (invoke $identity "null") (i32.const -1))
(assert_return (invoke $identity "errno") (i32.const 14))
(assert_return (invoke $identity "restore") (i32.const 1))
