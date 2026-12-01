(module (func (export "value") (result i32) i32.const 42))
(assert_return (invoke "value") (i32.const 42))
