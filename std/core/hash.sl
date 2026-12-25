/// Hashes: `Hasher` with what maps need of their keys, and FNV-1a, which gives the
/// same number in every run.

extern "C" fun slang_rt_hash_seed() -> u64;
extern "C" fun slang_rt_hash_bytes(start: u64, ptr: RawPtr, len: i64) -> u64;

/// Turns values into one number, for hash maps. An `op hash` gives it the parts
/// that make two values equal: `h.add(self.name.&);`.
///
/// The numbers differ from one run of a program to the next, so they are nothing
/// to store.
pub struct Hasher {
    state: u64;

    @[unsafe]
    pub fun new() -> Self {
        return Hasher.{ state: slang_rt_hash_seed() };
    }

    /// Continues from `state`, the seed of a map.
    @[inline]
    fun from_seed(state: u64) -> Self {
        return Hasher.{ state: state };
    }

    @[inline]
    pub fun add![T: Hash](self: *mut Self, value: *T) {
        __core_key_hash(value, self);
    }

    pub fun finish(self: *Self) -> u64 {
        return self.state;
    }

    @[inline]
    fun write_u64(self: *mut Self, v: u64) {
        // Multiplying carries changes upwards only, and out of the lower half of
        // the product. Both halves together depend on every bit in their low and in
        // their high bits, of which a map needs both.
        const h = ((self.state ^ v) as u128).wrapping_mul(0x9E3779B97F4A7C15);
        self.state = h as u64 ^ (h >> 64) as u64;
    }

    @[unsafe]
    fun write_bytes(self: *mut Self, bytes: []u8) {
        const h = slang_rt_hash_bytes(self.state, slice_ptr(bytes), bytes.len() as i64);
        self.state = h;
        self.write_u64(bytes.len() as u64);
    }
}

/// How a key of type `K` is given to a lookup such as `map.get(key)`, which only
/// looks at it: as it is when it can be copied, as `str` for a `String` (what
/// `op borrow` returns), and as `*K` for any other.
pub type Lent![K] = K;

@[intrinsic("key_hash")]
fun __core_key_hash![Q](key: *Q, h: *mut Hasher);
@[intrinsic("key_same")]
fun __core_key_same![K, Q](key: *K, wanted: *Q) -> bool;
@[intrinsic("key_lend")]
fun __core_key_lend![K](key: *K) -> Lent![K];

/// Lends a key to a lookup, in functions that work for any `K`.
@[inline]
pub fun lent![K](key: *K) -> Lent![K] {
    return __core_key_lend(key);
}

/// Hash of a `K`, or of a `Lent![K]`, which is the same. For containers.
@[inline]
pub fun hash_of_key![Q](key: *Q, seed: u64) -> u64 {
    var h = Hasher.from_seed(seed);
    __core_key_hash(key, h.&mut);
    return h.finish();
}

/// Whether `key` is the one that is looked for, a `K` or a `Lent![K]`. For
/// containers.
@[inline]
pub fun is_same_key![K, Q](key: *K, wanted: *Q) -> bool {
    return __core_key_same(key, wanted);
}

pub struct FnvHasher {
    state: u64;

    pub fun new() -> Self {
        return FnvHasher.{ state: 14695981039346656037 };
    }

    pub fun write_bytes(self: *mut Self, bytes: []u8) {
        const n = bytes.len();
        for var i: usize = 0; i < n; i += 1 {
            self.state = self.state ^ (bytes[i] as u64);
            self.state = self.state.wrapping_mul(1099511628211);
        }
    }

    pub fun write_u64(self: *mut Self, v: u64) {
        self.state = self.state ^ v;
        self.state = self.state.wrapping_mul(1099511628211);
    }

    pub fun finish(self: *Self) -> u64 {
        return self.state;
    }
}

pub fun fnv1a_bytes(bytes: []u8) -> u64 {
    var h = FnvHasher();
    h.write_bytes(bytes);
    return h.finish();
}

pub fun fnv1a_str(s: str) -> u64 {
    return fnv1a_bytes(s as []u8);
}
