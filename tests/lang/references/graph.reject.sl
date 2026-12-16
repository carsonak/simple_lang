//@ rule: region.graph
struct Ref { to: *i64; fun drop(self: *mut Self) { println(f"{self.to.*}"); } }
fun escape() -> *i64 {
    const x = 1;
    region r {
        const p = r.alloc(Ref.{ to: x.& }); //~ S0044
        return r.alloc(5);                  //~ S0041
    }
}
fun out() -> *mut Region { region r { return r; } } //~ S0039
