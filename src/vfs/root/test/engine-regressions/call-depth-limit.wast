;; Keep the evaluator's increased bounded call capacity observable.
(module
  (func $count (param $remaining i32) (result i32)
    local.get $remaining
    i32.eqz
    if (result i32)
      i32.const 7
    else
      local.get $remaining
      i32.const 1
      i32.sub
      call $count
    end)
  (func (export "count") (param i32) (result i32)
    local.get 0
    call $count))

;; The wrapper plus 511 recursive activations fit in the 512-frame bound.
(assert_return (invoke "count" (i32.const 510)) (i32.const 7))
;; One additional activation is rejected with the evaluator's bounded trap.
(assert_trap (invoke "count" (i32.const 511)) "call stack exhausted")
