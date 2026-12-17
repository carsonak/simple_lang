pub struct File {
    title: String;
    pub fun name(self: *Self) -> str { return self.title as str; }
    fun drop(self: *mut Self) { println(f"close {self.title}"); }
}
pub fun open(name: str) -> File { println(f"open {name}"); return File.{ title: String(name) }; }
