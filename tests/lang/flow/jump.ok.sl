//@ rule: flow.jump
fun f() { :outer for { for { break :outer; } } for { continue; } }
