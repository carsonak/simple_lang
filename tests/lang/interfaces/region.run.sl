//@ rule: interface.value
import std.collections;
import std.core;
interface Named { fun name(self: *Self) -> str; fun copy(self: *Self) -> String; }
struct Pet { name: String; toys: collections.Vec![String]; fun name(self: *Self) -> str { return self.name as str; } fun copy(self: *Self) -> String { return f"{self.name} {self.toys[0]}"; } fun drop(self: *mut Self) { println(f"drop {self.name}"); } }
struct Empty { fun name(self: *Self) -> str { return "empty"; } fun copy(self: *Self) -> String { return String("-"); } }
/// What a region holds is copied out with the value.
fun made() -> core.Owned![Named] {
    region r {
        const pet = Pet.{ name: String("a name that is long enough"), toys: collections.Vec.from([String("ball")]) };
        const inside = core.Owned(move pet) as core.Owned![Named];
        return move inside;
    }
}
fun main() {
    const pet = made();
    println(pet.copy());
    region r { const c = pet.copy@(region: r)(); println(c); }
    var other: Option![core.Owned![Named]] = Option.Some(core.Owned(Empty()) as core.Owned![Named]);
    match other { Option.Some(o) => println(o.name()), Option.None => {} }
    other = Option.Some(move pet);
    println("end");
}
