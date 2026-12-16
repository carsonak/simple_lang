//@ rule: region.graph
// What `r.alloc` put in a region is destroyed with it, the newest first.
struct Note { id: i64; pub fun drop(self: *mut Self) { println(f"drop {self.id}"); } }
fun main() {
    region r {
        const first = r.alloc(Note.{ id: 1 });
        for i <- 2..4 { _ = r.alloc(Note.{ id: i }); }
        println(f"used {first.id}");
    }
    println("after");
}
