//@ rule: type.size
struct Node { value: i64; next: *Node; }
enum Tree { Leaf, Branch(*Tree, *Tree) }
