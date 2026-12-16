import files;
import std.collections;

/// Owns files that another module opened.
pub struct Pool {
    kept: collections.Vec![files.File];
    pub fun new() -> Self { return Pool.{ kept: collections.Vec![files.File]() }; }
    pub fun keep(self: *mut Self, file: files.File) { self.kept.push(move file); }
    pub fun give_back(self: *mut Self) -> Option![files.File] { return self.kept.pop(); }
}
pub fun close_all(pool: Pool) { println(f"closing {pool.kept.len()}"); }
