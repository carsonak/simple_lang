pub fun Square.area(self: *Self) -> i64 { return self.side * self.side; }
pub fun square(side: i64) -> Square { return Square.{ side: side }; }
