pub const UNIT = 1;
pub const SIDES = 4;
pub struct Square {
    pub side: i64;
    pub fun area(self: *Self) -> i64 { return self.side * self.side; }
    pub fun name(self: *Self) -> str { return "square"; }
}
