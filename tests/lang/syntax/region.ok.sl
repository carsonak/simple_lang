//@ rule: syntax.region
fun f() {
    var pool = Region.new();
    region r { _ = r.&; }
    region r(from: pool.&mut) { _ = r.&; }
}
