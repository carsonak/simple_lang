pub struct area { //~ S0001
    pub size: i64;

    pub fun calc(self: Self) -> i64 { return self.size; }
}

pub fun measure() -> i64 { return area.{ size: 5 }.calc(); }
