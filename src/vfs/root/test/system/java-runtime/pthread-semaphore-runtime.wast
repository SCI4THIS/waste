;; Unnamed process-private semaphores, C/C++ handoff and async-signal-safe posting.
(module $semaphore
  (import "waste-runtime" "memory" (memory 4))
  (import "libc" "open" (func $open (param i32 i32 i32) (result i32)))
  (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
  (import "libc" "close" (func $close (param i32) (result i32)))
  (data (i32.const 180000) "/tmp/java-semaphore.bin\00")
  (data (i32.const 180064) "/tmp/java-semaphore-status.txt\00")
  (func $capture (param $path i32) (param $out i32) (param $count i32) (result i32)
    (local $fd i32) (local $bytes i32)
    local.get $path i32.const 0 i32.const 0 call $open local.set $fd
    local.get $fd local.get $out local.get $count call $read local.set $bytes
    local.get $fd call $close drop local.get $bytes)
  (func (export "capture") (result i32)
    i32.const 180000 i32.const 182000 i32.const 637 call $capture)
  (func (export "status") (result i32)
    i32.const 180064 i32.const 184000 i32.const 8 call $capture i32.const 2 i32.eq
    i32.const 184000 i32.load16_u i32.const 0x0a30 i32.eq i32.and)
  (func (export "value") (param i32) (result i32)
    i32.const 182000 local.get 0 i32.const 4 i32.mul i32.add i32.load))
(assert_return (invoke $semaphore "capture") (i32.const 636))
(assert_return (invoke $semaphore "status") (i32.const 1))
;; 0: object size/alignment/token bound [0]
(assert_return (invoke $semaphore "value" (i32.const 0)) (i32.const 32))
;; 1: object size/alignment/token bound [1]
(assert_return (invoke $semaphore "value" (i32.const 1)) (i32.const 8))
;; 2: object size/alignment/token bound [2]
(assert_return (invoke $semaphore "value" (i32.const 2)) (i32.const 2147483647))
;; 3: sysconf value/count and preserved errno [0]
(assert_return (invoke $semaphore "value" (i32.const 3)) (i32.const 2147483647))
;; 4: sysconf value/count and preserved errno [1]
(assert_return (invoke $semaphore "value" (i32.const 4)) (i32.const -1))
;; 5: sysconf value/count and preserved errno [2]
(assert_return (invoke $semaphore "value" (i32.const 5)) (i32.const 73))
;; 6: null initialization [0]
(assert_return (invoke $semaphore "value" (i32.const 6)) (i32.const -1))
;; 7: null initialization [1]
(assert_return (invoke $semaphore "value" (i32.const 7)) (i32.const 22))
;; 8: process-shared unsupported, object unchanged [0]
(assert_return (invoke $semaphore "value" (i32.const 8)) (i32.const -1))
;; 9: process-shared unsupported, object unchanged [1]
(assert_return (invoke $semaphore "value" (i32.const 9)) (i32.const 95))
;; 10: process-shared unsupported, object unchanged [2]
(assert_return (invoke $semaphore "value" (i32.const 10)) (i32.const 1))
;; 11: initial value overflow, object unchanged [0]
(assert_return (invoke $semaphore "value" (i32.const 11)) (i32.const -1))
;; 12: initial value overflow, object unchanged [1]
(assert_return (invoke $semaphore "value" (i32.const 12)) (i32.const 22))
;; 13: initial value overflow, object unchanged [2]
(assert_return (invoke $semaphore "value" (i32.const 13)) (i32.const 1))
;; 14: init, preserved errno and value [0]
(assert_return (invoke $semaphore "value" (i32.const 14)) (i32.const 0))
;; 15: init, preserved errno and value [1]
(assert_return (invoke $semaphore "value" (i32.const 15)) (i32.const 74))
;; 16: init, preserved errno and value [2]
(assert_return (invoke $semaphore "value" (i32.const 16)) (i32.const 0))
;; 17: init, preserved errno and value [3]
(assert_return (invoke $semaphore "value" (i32.const 17)) (i32.const 2))
;; 18: try consumption and value [0]
(assert_return (invoke $semaphore "value" (i32.const 18)) (i32.const 0))
;; 19: try consumption and value [1]
(assert_return (invoke $semaphore "value" (i32.const 19)) (i32.const 0))
;; 20: try consumption and value [2]
(assert_return (invoke $semaphore "value" (i32.const 20)) (i32.const 1))
;; 21: wait consumption and value, preserved errno [0]
(assert_return (invoke $semaphore "value" (i32.const 21)) (i32.const 0))
;; 22: wait consumption and value, preserved errno [1]
(assert_return (invoke $semaphore "value" (i32.const 22)) (i32.const 0))
;; 23: wait consumption and value, preserved errno [2]
(assert_return (invoke $semaphore "value" (i32.const 23)) (i32.const 0))
;; 24: wait consumption and value, preserved errno [3]
(assert_return (invoke $semaphore "value" (i32.const 24)) (i32.const 74))
;; 25: empty try [0]
(assert_return (invoke $semaphore "value" (i32.const 25)) (i32.const -1))
;; 26: empty try [1]
(assert_return (invoke $semaphore "value" (i32.const 26)) (i32.const 11))
;; 27: invalid nsec [0]
(assert_return (invoke $semaphore "value" (i32.const 27)) (i32.const -1))
;; 28: invalid nsec [1]
(assert_return (invoke $semaphore "value" (i32.const 28)) (i32.const 22))
;; 29: negative nsec [0]
(assert_return (invoke $semaphore "value" (i32.const 29)) (i32.const -1))
;; 30: negative nsec [1]
(assert_return (invoke $semaphore "value" (i32.const 30)) (i32.const 22))
;; 31: null deadline [0]
(assert_return (invoke $semaphore "value" (i32.const 31)) (i32.const -1))
;; 32: null deadline [1]
(assert_return (invoke $semaphore "value" (i32.const 32)) (i32.const 22))
;; 33: deadline overflow [0]
(assert_return (invoke $semaphore "value" (i32.const 33)) (i32.const -1))
;; 34: deadline overflow [1]
(assert_return (invoke $semaphore "value" (i32.const 34)) (i32.const 75))
;; 35: expired deadline [0]
(assert_return (invoke $semaphore "value" (i32.const 35)) (i32.const -1))
;; 36: expired deadline [1]
(assert_return (invoke $semaphore "value" (i32.const 36)) (i32.const 110))
;; 37: elapsed real deadline [0]
(assert_return (invoke $semaphore "value" (i32.const 37)) (i32.const -1))
;; 38: elapsed real deadline [1]
(assert_return (invoke $semaphore "value" (i32.const 38)) (i32.const 110))
;; 39: deadline reached
(assert_return (invoke $semaphore "value" (i32.const 39)) (i32.const 1))
;; 40: immediate timed wait ignores expired time [0]
(assert_return (invoke $semaphore "value" (i32.const 40)) (i32.const 0))
;; 41: immediate timed wait ignores expired time [1]
(assert_return (invoke $semaphore "value" (i32.const 41)) (i32.const 0))
;; 42: immediate timed wait ignores expired time [2]
(assert_return (invoke $semaphore "value" (i32.const 42)) (i32.const 75))
;; 43: immediate timed wait need not validate nsec [0]
(assert_return (invoke $semaphore "value" (i32.const 43)) (i32.const 0))
;; 44: immediate timed wait need not validate nsec [1]
(assert_return (invoke $semaphore "value" (i32.const 44)) (i32.const 0))
;; 45: immediate timed wait need not validate nsec [2]
(assert_return (invoke $semaphore "value" (i32.const 45)) (i32.const 75))
;; 46: max init/post overflow [0]
(assert_return (invoke $semaphore "value" (i32.const 46)) (i32.const 0))
;; 47: max init/post overflow [1]
(assert_return (invoke $semaphore "value" (i32.const 47)) (i32.const -1))
;; 48: max init/post overflow [2]
(assert_return (invoke $semaphore "value" (i32.const 48)) (i32.const 75))
;; 49: overflow preserves count [0]
(assert_return (invoke $semaphore "value" (i32.const 49)) (i32.const 0))
;; 50: overflow preserves count [1]
(assert_return (invoke $semaphore "value" (i32.const 50)) (i32.const 2147483647))
;; 51: maximum try consumes one [0]
(assert_return (invoke $semaphore "value" (i32.const 51)) (i32.const 0))
;; 52: maximum try consumes one [1]
(assert_return (invoke $semaphore "value" (i32.const 52)) (i32.const 0))
;; 53: maximum try consumes one [2]
(assert_return (invoke $semaphore "value" (i32.const 53)) (i32.const 2147483646))
;; 54: restore maximum/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 54)) (i32.const 0))
;; 55: restore maximum/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 55)) (i32.const 0))
;; 56: destroy
(assert_return (invoke $semaphore "value" (i32.const 56)) (i32.const 0))
;; 57: double destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 57)) (i32.const -1))
;; 58: double destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 58)) (i32.const 22))
;; 59: post destroyed [0]
(assert_return (invoke $semaphore "value" (i32.const 59)) (i32.const -1))
;; 60: post destroyed [1]
(assert_return (invoke $semaphore "value" (i32.const 60)) (i32.const 22))
;; 61: wait destroyed [0]
(assert_return (invoke $semaphore "value" (i32.const 61)) (i32.const -1))
;; 62: wait destroyed [1]
(assert_return (invoke $semaphore "value" (i32.const 62)) (i32.const 22))
;; 63: try destroyed [0]
(assert_return (invoke $semaphore "value" (i32.const 63)) (i32.const -1))
;; 64: try destroyed [1]
(assert_return (invoke $semaphore "value" (i32.const 64)) (i32.const 22))
;; 65: timed destroyed [0]
(assert_return (invoke $semaphore "value" (i32.const 65)) (i32.const -1))
;; 66: timed destroyed [1]
(assert_return (invoke $semaphore "value" (i32.const 66)) (i32.const 22))
;; 67: get destroyed [0]
(assert_return (invoke $semaphore "value" (i32.const 67)) (i32.const -1))
;; 68: get destroyed [1]
(assert_return (invoke $semaphore "value" (i32.const 68)) (i32.const 22))
;; 69: get failure preserves output
(assert_return (invoke $semaphore "value" (i32.const 69)) (i32.const -123))
;; 70: reuse destroyed object [0]
(assert_return (invoke $semaphore "value" (i32.const 70)) (i32.const 0))
;; 71: reuse destroyed object [1]
(assert_return (invoke $semaphore "value" (i32.const 71)) (i32.const 0))
;; 72: C++ DSO and entry present [0]
(assert_return (invoke $semaphore "value" (i32.const 72)) (i32.const 1))
;; 73: C++ DSO and entry present [1]
(assert_return (invoke $semaphore "value" (i32.const 73)) (i32.const 1))
;; 74: initialize six synchronization objects [0]
(assert_return (invoke $semaphore "value" (i32.const 74)) (i32.const 0))
;; 75: initialize six synchronization objects [1]
(assert_return (invoke $semaphore "value" (i32.const 75)) (i32.const 0))
;; 76: initialize six synchronization objects [2]
(assert_return (invoke $semaphore "value" (i32.const 76)) (i32.const 0))
;; 77: initialize six synchronization objects [3]
(assert_return (invoke $semaphore "value" (i32.const 77)) (i32.const 0))
;; 78: initialize six synchronization objects [4]
(assert_return (invoke $semaphore "value" (i32.const 78)) (i32.const 0))
;; 79: initialize six synchronization objects [5]
(assert_return (invoke $semaphore "value" (i32.const 79)) (i32.const 0))
;; 80: create four C/C++ workers [0]
(assert_return (invoke $semaphore "value" (i32.const 80)) (i32.const 0))
;; 81: create four C/C++ workers [1]
(assert_return (invoke $semaphore "value" (i32.const 81)) (i32.const 0))
;; 82: create four C/C++ workers [2]
(assert_return (invoke $semaphore "value" (i32.const 82)) (i32.const 0))
;; 83: create four C/C++ workers [3]
(assert_return (invoke $semaphore "value" (i32.const 83)) (i32.const 0))
;; 84: four ready tokens [0]
(assert_return (invoke $semaphore "value" (i32.const 84)) (i32.const 0))
;; 85: four ready tokens [1]
(assert_return (invoke $semaphore "value" (i32.const 85)) (i32.const 0))
;; 86: four ready tokens [2]
(assert_return (invoke $semaphore "value" (i32.const 86)) (i32.const 0))
;; 87: four ready tokens [3]
(assert_return (invoke $semaphore "value" (i32.const 87)) (i32.const 0))
;; 88: busy destruction and empty value [0]
(assert_return (invoke $semaphore "value" (i32.const 88)) (i32.const -1))
;; 89: busy destruction and empty value [1]
(assert_return (invoke $semaphore "value" (i32.const 89)) (i32.const 16))
;; 90: busy destruction and empty value [2]
(assert_return (invoke $semaphore "value" (i32.const 90)) (i32.const 0))
;; 91: busy destruction and empty value [3]
(assert_return (invoke $semaphore "value" (i32.const 91)) (i32.const 0))
;; 92: release four workers [0]
(assert_return (invoke $semaphore "value" (i32.const 92)) (i32.const 0))
;; 93: release four workers [1]
(assert_return (invoke $semaphore "value" (i32.const 93)) (i32.const 0))
;; 94: release four workers [2]
(assert_return (invoke $semaphore "value" (i32.const 94)) (i32.const 0))
;; 95: release four workers [3]
(assert_return (invoke $semaphore "value" (i32.const 95)) (i32.const 0))
;; 96: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [0]
(assert_return (invoke $semaphore "value" (i32.const 96)) (i32.const 0))
;; 97: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [1]
(assert_return (invoke $semaphore "value" (i32.const 97)) (i32.const 0))
;; 98: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [2]
(assert_return (invoke $semaphore "value" (i32.const 98)) (i32.const 16))
;; 99: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [3]
(assert_return (invoke $semaphore "value" (i32.const 99)) (i32.const 16))
;; 100: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [4]
(assert_return (invoke $semaphore "value" (i32.const 100)) (i32.const 16))
;; 101: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [5]
(assert_return (invoke $semaphore "value" (i32.const 101)) (i32.const 80))
;; 102: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [6]
(assert_return (invoke $semaphore "value" (i32.const 102)) (i32.const 1000))
;; 103: worker 0: join/errors/published value/exclusion/posts/errno/result/waits [7]
(assert_return (invoke $semaphore "value" (i32.const 103)) (i32.const 16))
;; 104: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [0]
(assert_return (invoke $semaphore "value" (i32.const 104)) (i32.const 0))
;; 105: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [1]
(assert_return (invoke $semaphore "value" (i32.const 105)) (i32.const 0))
;; 106: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [2]
(assert_return (invoke $semaphore "value" (i32.const 106)) (i32.const 16))
;; 107: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [3]
(assert_return (invoke $semaphore "value" (i32.const 107)) (i32.const 16))
;; 108: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [4]
(assert_return (invoke $semaphore "value" (i32.const 108)) (i32.const 16))
;; 109: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [5]
(assert_return (invoke $semaphore "value" (i32.const 109)) (i32.const 81))
;; 110: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [6]
(assert_return (invoke $semaphore "value" (i32.const 110)) (i32.const 1001))
;; 111: worker 1: join/errors/published value/exclusion/posts/errno/result/waits [7]
(assert_return (invoke $semaphore "value" (i32.const 111)) (i32.const 16))
;; 112: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [0]
(assert_return (invoke $semaphore "value" (i32.const 112)) (i32.const 0))
;; 113: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [1]
(assert_return (invoke $semaphore "value" (i32.const 113)) (i32.const 0))
;; 114: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [2]
(assert_return (invoke $semaphore "value" (i32.const 114)) (i32.const 16))
;; 115: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [3]
(assert_return (invoke $semaphore "value" (i32.const 115)) (i32.const 16))
;; 116: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [4]
(assert_return (invoke $semaphore "value" (i32.const 116)) (i32.const 16))
;; 117: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [5]
(assert_return (invoke $semaphore "value" (i32.const 117)) (i32.const 82))
;; 118: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [6]
(assert_return (invoke $semaphore "value" (i32.const 118)) (i32.const 1002))
;; 119: worker 2: join/errors/published value/exclusion/posts/errno/result/waits [7]
(assert_return (invoke $semaphore "value" (i32.const 119)) (i32.const 16))
;; 120: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [0]
(assert_return (invoke $semaphore "value" (i32.const 120)) (i32.const 0))
;; 121: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [1]
(assert_return (invoke $semaphore "value" (i32.const 121)) (i32.const 0))
;; 122: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [2]
(assert_return (invoke $semaphore "value" (i32.const 122)) (i32.const 16))
;; 123: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [3]
(assert_return (invoke $semaphore "value" (i32.const 123)) (i32.const 16))
;; 124: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [4]
(assert_return (invoke $semaphore "value" (i32.const 124)) (i32.const 16))
;; 125: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [5]
(assert_return (invoke $semaphore "value" (i32.const 125)) (i32.const 83))
;; 126: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [6]
(assert_return (invoke $semaphore "value" (i32.const 126)) (i32.const 1003))
;; 127: worker 3: join/errors/published value/exclusion/posts/errno/result/waits [7]
(assert_return (invoke $semaphore "value" (i32.const 127)) (i32.const 16))
;; 128: 64 handoffs and paired publication [0]
(assert_return (invoke $semaphore "value" (i32.const 128)) (i32.const 64))
;; 129: 64 handoffs and paired publication [1]
(assert_return (invoke $semaphore "value" (i32.const 129)) (i32.const 1))
;; 130: final turn 0: get/value/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 130)) (i32.const 0))
;; 131: final turn 0: get/value/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 131)) (i32.const 1))
;; 132: final turn 0: get/value/destroy [2]
(assert_return (invoke $semaphore "value" (i32.const 132)) (i32.const 0))
;; 133: final turn 1: get/value/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 133)) (i32.const 0))
;; 134: final turn 1: get/value/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 134)) (i32.const 0))
;; 135: final turn 1: get/value/destroy [2]
(assert_return (invoke $semaphore "value" (i32.const 135)) (i32.const 0))
;; 136: final turn 2: get/value/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 136)) (i32.const 0))
;; 137: final turn 2: get/value/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 137)) (i32.const 0))
;; 138: final turn 2: get/value/destroy [2]
(assert_return (invoke $semaphore "value" (i32.const 138)) (i32.const 0))
;; 139: final turn 3: get/value/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 139)) (i32.const 0))
;; 140: final turn 3: get/value/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 140)) (i32.const 0))
;; 141: final turn 3: get/value/destroy [2]
(assert_return (invoke $semaphore "value" (i32.const 141)) (i32.const 0))
;; 142: destroy barrier semaphores and close DSO [0]
(assert_return (invoke $semaphore "value" (i32.const 142)) (i32.const 0))
;; 143: destroy barrier semaphores and close DSO [1]
(assert_return (invoke $semaphore "value" (i32.const 143)) (i32.const 0))
;; 144: destroy barrier semaphores and close DSO [2]
(assert_return (invoke $semaphore "value" (i32.const 144)) (i32.const 0))
;; 145: signal semaphore init/action/alarm [0]
(assert_return (invoke $semaphore "value" (i32.const 145)) (i32.const 0))
;; 146: signal semaphore init/action/alarm [1]
(assert_return (invoke $semaphore "value" (i32.const 146)) (i32.const 0))
;; 147: signal semaphore init/action/alarm [2]
(assert_return (invoke $semaphore "value" (i32.const 147)) (i32.const 0))
;; 148: wait interrupted after posting handler [0]
(assert_return (invoke $semaphore "value" (i32.const 148)) (i32.const -1))
;; 149: wait interrupted after posting handler [1]
(assert_return (invoke $semaphore "value" (i32.const 149)) (i32.const 4))
;; 150: caught signal, handler result/errno [0]
(assert_return (invoke $semaphore "value" (i32.const 150)) (i32.const 1))
;; 151: caught signal, handler result/errno [1]
(assert_return (invoke $semaphore "value" (i32.const 151)) (i32.const 0))
;; 152: caught signal, handler result/errno [2]
(assert_return (invoke $semaphore "value" (i32.const 152)) (i32.const 76))
;; 153: retained permit, retry and final empty value/destroy [0]
(assert_return (invoke $semaphore "value" (i32.const 153)) (i32.const 0))
;; 154: retained permit, retry and final empty value/destroy [1]
(assert_return (invoke $semaphore "value" (i32.const 154)) (i32.const 1))
;; 155: retained permit, retry and final empty value/destroy [2]
(assert_return (invoke $semaphore "value" (i32.const 155)) (i32.const 0))
;; 156: retained permit, retry and final empty value/destroy [3]
(assert_return (invoke $semaphore "value" (i32.const 156)) (i32.const 0))
;; 157: retained permit, retry and final empty value/destroy [4]
(assert_return (invoke $semaphore "value" (i32.const 157)) (i32.const 0))
;; 158: retained permit, retry and final empty value/destroy [5]
(assert_return (invoke $semaphore "value" (i32.const 158)) (i32.const 0))
