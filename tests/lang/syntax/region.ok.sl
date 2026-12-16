//@ rule: syntax.region
fun f() {
    var pool = Region();
    region r { _ = r.&; }
    region r(cap: 64) { _ = r.&; }
    region { }
    region r(from: pool.&mut) { _ = r.&; }
}
