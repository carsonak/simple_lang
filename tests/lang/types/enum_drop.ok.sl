//@ rule: enum.drop
enum Shape {
    Dot,
    Named(String),
    fun is_dot(self: *Self) -> bool { return match self.* { Shape.Dot => true, Shape.Named(_) => false }; }
}
