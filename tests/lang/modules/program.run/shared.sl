import std.collections;

struct Point {
    x: i64;
    y: i64;

    fun sum(self: Self) -> i64 {
        const all = collections.Vec.from([self.x, self.y]); // an import of this file only
        return all[0] + all[1];
    }
}

fun greet(name: str) -> String { return f"{name} {punctuated()}"; }
