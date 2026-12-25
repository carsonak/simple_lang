pub struct Area {
    pub size: i64;

    pub fun calc(self: Self) -> i64 { return self.size; }
}

pub fun measure() -> i64 { return Area.{ size: 5 }.calc(); }
