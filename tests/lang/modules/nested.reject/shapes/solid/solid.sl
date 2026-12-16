// A nested module that uses the one around it.
import shapes;
import shapes.flat;
pub const SIDES = flat.SIDES + 2;
pub fun volume![T: shapes.Shape](base: *T, height: i64) -> i64 { return base.area() * height; }
