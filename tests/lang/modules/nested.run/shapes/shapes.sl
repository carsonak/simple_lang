/// What every shape can do.
pub interface Shape {
    fun area(self: *Self) -> i64;
    fun name(self: *Self) -> str;
}

pub fun describe![T: Shape](shape: *T) -> String { return f"{shape.name()} of {padded(shape.area())}"; }
