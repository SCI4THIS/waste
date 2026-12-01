;; Host timeout/cancellation must still be polled on repeated parked resumes.
(module
  (memory 1 1 shared)
  (func (export "wait") (result i32)
    i32.const 0 i32.const 0 i64.const -1 memory.atomic.wait32))
(assert_return (invoke "wait") (i32.const 0))
