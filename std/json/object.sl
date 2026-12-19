/// Objects of JSON: their members, sorted by key so that a lookup halves what
/// is left at each step.

import std.collections;
import std.core;

/// One member of an object: a key and its value.
pub struct JsonMember {
    pub key: String;
    pub value: JsonValue;
}

/// An object of JSON. Its members are sorted by key, each key once; of
/// duplicate keys in a document the last one wins. The order of the document
/// is not kept, which JSON leaves open, and writing gives the same text for
/// the same members.
pub struct JsonObject {
    members: collections.Vec![JsonMember];

    /// An object without members.
    pub fun new() -> Self {
        return JsonObject.{ members: collections.Vec![JsonMember]() };
    }

    /// Makes an object of `members` in any order, keeping the last of each key.
    pub fun of(members: collections.Vec![JsonMember]) -> Self {
        var sorted = move members;
        // A stable sort keeps duplicates in the order read, so the last of
        // each run is the one that wins.
        collections.sort_by(sorted[..], fun(a: *JsonMember, b: *JsonMember) -> core.Ordering {
            return core.compare(a.key[..].&, b.key[..].&);
        });
        const n = sorted.len();
        var kept: usize = 0;
        for i <- 0..n {
            if i + 1 < n and sorted[i].key[..] == sorted[i + 1].key[..] {
                continue;
            }
            sorted.swap(kept, i);
            kept += 1;
        }
        sorted.truncate(kept);
        return JsonObject.{ members: move sorted };
    }

    /// How many members it has.
    pub fun len(self: *Self) -> usize {
        return self.members.len();
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.members.is_empty();
    }

    /// The value of member `key`, if there is one.
    pub fun get(self: *Self, key: str) -> Option![*JsonValue] {
        var low: usize = 0;
        var high = self.members.len();
        for low < high {
            const mid = low + (high - low) / 2;
            const m = self.members[mid].&;
            match core.compare(m.key[..].&, key.&) {
                core.Ordering.Less => { low = mid + 1; },
                core.Ordering.Greater => { high = mid; },
                core.Ordering.Equal => { return Option![*JsonValue].Some(m.value.&); },
            }
        }
        return Option![*JsonValue].None;
    }

    /// The members, sorted by key.
    pub fun members(self: *Self) -> []JsonMember {
        return self.members[..];
    }
}
