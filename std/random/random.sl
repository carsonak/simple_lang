/// @file std/random/random.sl
/// @brief Random numbers from ChaCha8: fast, and with a sequence that a seed
///        repeats on every machine and in every later version.
///
/// No one can predict the numbers without the seed, but keys and tokens
/// still come from the system's source of random bytes, not from here.
/// There is no shared generator: each owner has its own.


extern "C" fun slang_rt_os_getrandom(buf: RawPtr, len: i64) -> i64;

/// A generator of random numbers.
pub struct Random {
    key: [8]u32;
    counter: u64;
    block: [16]u32;
    used: usize; ///< Words of `block` handed out.

    /// A generator that starts from the system's random bytes.
    @[unsafe]
    pub fun new() -> Random {
        var seed: [4]u64 = [0, 0, 0, 0];
        const got = slang_rt_os_getrandom(seed.&mut as RawPtr, 32);
        if got != 32 {
            panic("the system gave no random bytes");
        }
        return Random.from_words(seed);
    }

    /// A generator that gives the same numbers for the same seed, on every
    /// machine: for tests and simulations.
    pub fun seeded(seed: u64) -> Random {
        // SplitMix64 spreads the seed over the whole key.
        var state = seed;
        var words: [4]u64 = [0, 0, 0, 0];
        for i <- 0..4 {
            state = state.wrapping_add(0x9e3779b97f4a7c15);
            var z = state;
            z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
            words[i] = z ^ (z >> 31);
        }
        return Random.from_words(words);
    }

    /// A generator whose ChaCha8 key is these 32 bytes, as four words.
    fun from_words(words: [4]u64) -> Random {
        var key: [8]u32 = [0, 0, 0, 0, 0, 0, 0, 0];
        for i <- 0..4 {
            key[2 * i] = words[i] as u32;
            key[2 * i + 1] = (words[i] >> 32) as u32;
        }
        return Random.{
            key: key,
            counter: 0,
            block: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            used: 16,
        };
    }

    /// The generator whose ChaCha8 key is `key`, for checks against the
    /// published vectors.
    pub fun with_key(key: [32]u8) -> Random {
        var words: [4]u64 = [0, 0, 0, 0];
        for i <- 0..32 {
            words[i / 8] |= key[i] as u64 << ((i % 8) * 8) as u64;
        }
        return Random.from_words(words);
    }

    /// The next 32 bits of the ChaCha8 stream.
    fun word(self: *mut Self) -> u32 {
        if self.used == 16 {
            self.refill();
        }
        const w = self.block[self.used];
        self.used += 1;
        return w;
    }

    /// Makes the next block of 64 bytes: ChaCha with 8 rounds, a 64-bit
    /// counter and a nonce of zero.
    fun refill(self: *mut Self) {
        var x0: u32 = 0x61707865;
        var x1: u32 = 0x3320646e;
        var x2: u32 = 0x79622d32;
        var x3: u32 = 0x6b206574;
        var x4: u32 = self.key[0];
        var x5: u32 = self.key[1];
        var x6: u32 = self.key[2];
        var x7: u32 = self.key[3];
        var x8: u32 = self.key[4];
        var x9: u32 = self.key[5];
        var x10: u32 = self.key[6];
        var x11: u32 = self.key[7];
        var x12: u32 = self.counter as u32;
        var x13: u32 = (self.counter >> 32) as u32;
        var x14: u32 = 0;
        var x15: u32 = 0;
        // Eight rounds, two at a time; in plain variables, so that they
        // stay in registers.
        for _ <- 0..4 {
            x0 = x0.wrapping_add(x4);
            x12 ^= x0;
            x12 = (x12 << 16) | (x12 >> 16);
            x8 = x8.wrapping_add(x12);
            x4 ^= x8;
            x4 = (x4 << 12) | (x4 >> 20);
            x0 = x0.wrapping_add(x4);
            x12 ^= x0;
            x12 = (x12 << 8) | (x12 >> 24);
            x8 = x8.wrapping_add(x12);
            x4 ^= x8;
            x4 = (x4 << 7) | (x4 >> 25);
            x1 = x1.wrapping_add(x5);
            x13 ^= x1;
            x13 = (x13 << 16) | (x13 >> 16);
            x9 = x9.wrapping_add(x13);
            x5 ^= x9;
            x5 = (x5 << 12) | (x5 >> 20);
            x1 = x1.wrapping_add(x5);
            x13 ^= x1;
            x13 = (x13 << 8) | (x13 >> 24);
            x9 = x9.wrapping_add(x13);
            x5 ^= x9;
            x5 = (x5 << 7) | (x5 >> 25);
            x2 = x2.wrapping_add(x6);
            x14 ^= x2;
            x14 = (x14 << 16) | (x14 >> 16);
            x10 = x10.wrapping_add(x14);
            x6 ^= x10;
            x6 = (x6 << 12) | (x6 >> 20);
            x2 = x2.wrapping_add(x6);
            x14 ^= x2;
            x14 = (x14 << 8) | (x14 >> 24);
            x10 = x10.wrapping_add(x14);
            x6 ^= x10;
            x6 = (x6 << 7) | (x6 >> 25);
            x3 = x3.wrapping_add(x7);
            x15 ^= x3;
            x15 = (x15 << 16) | (x15 >> 16);
            x11 = x11.wrapping_add(x15);
            x7 ^= x11;
            x7 = (x7 << 12) | (x7 >> 20);
            x3 = x3.wrapping_add(x7);
            x15 ^= x3;
            x15 = (x15 << 8) | (x15 >> 24);
            x11 = x11.wrapping_add(x15);
            x7 ^= x11;
            x7 = (x7 << 7) | (x7 >> 25);
            x0 = x0.wrapping_add(x5);
            x15 ^= x0;
            x15 = (x15 << 16) | (x15 >> 16);
            x10 = x10.wrapping_add(x15);
            x5 ^= x10;
            x5 = (x5 << 12) | (x5 >> 20);
            x0 = x0.wrapping_add(x5);
            x15 ^= x0;
            x15 = (x15 << 8) | (x15 >> 24);
            x10 = x10.wrapping_add(x15);
            x5 ^= x10;
            x5 = (x5 << 7) | (x5 >> 25);
            x1 = x1.wrapping_add(x6);
            x12 ^= x1;
            x12 = (x12 << 16) | (x12 >> 16);
            x11 = x11.wrapping_add(x12);
            x6 ^= x11;
            x6 = (x6 << 12) | (x6 >> 20);
            x1 = x1.wrapping_add(x6);
            x12 ^= x1;
            x12 = (x12 << 8) | (x12 >> 24);
            x11 = x11.wrapping_add(x12);
            x6 ^= x11;
            x6 = (x6 << 7) | (x6 >> 25);
            x2 = x2.wrapping_add(x7);
            x13 ^= x2;
            x13 = (x13 << 16) | (x13 >> 16);
            x8 = x8.wrapping_add(x13);
            x7 ^= x8;
            x7 = (x7 << 12) | (x7 >> 20);
            x2 = x2.wrapping_add(x7);
            x13 ^= x2;
            x13 = (x13 << 8) | (x13 >> 24);
            x8 = x8.wrapping_add(x13);
            x7 ^= x8;
            x7 = (x7 << 7) | (x7 >> 25);
            x3 = x3.wrapping_add(x4);
            x14 ^= x3;
            x14 = (x14 << 16) | (x14 >> 16);
            x9 = x9.wrapping_add(x14);
            x4 ^= x9;
            x4 = (x4 << 12) | (x4 >> 20);
            x3 = x3.wrapping_add(x4);
            x14 ^= x3;
            x14 = (x14 << 8) | (x14 >> 24);
            x9 = x9.wrapping_add(x14);
            x4 ^= x9;
            x4 = (x4 << 7) | (x4 >> 25);
        }
        self.block[0] = x0.wrapping_add(0x61707865);
        self.block[1] = x1.wrapping_add(0x3320646e);
        self.block[2] = x2.wrapping_add(0x79622d32);
        self.block[3] = x3.wrapping_add(0x6b206574);
        self.block[4] = x4.wrapping_add(self.key[0]);
        self.block[5] = x5.wrapping_add(self.key[1]);
        self.block[6] = x6.wrapping_add(self.key[2]);
        self.block[7] = x7.wrapping_add(self.key[3]);
        self.block[8] = x8.wrapping_add(self.key[4]);
        self.block[9] = x9.wrapping_add(self.key[5]);
        self.block[10] = x10.wrapping_add(self.key[6]);
        self.block[11] = x11.wrapping_add(self.key[7]);
        self.block[12] = x12.wrapping_add(self.counter as u32);
        self.block[13] = x13.wrapping_add((self.counter >> 32) as u32);
        self.block[14] = x14.wrapping_add(0);
        self.block[15] = x15.wrapping_add(0);
        self.counter = self.counter.wrapping_add(1);
        self.used = 0;
    }

    /// 64 random bits.
    pub fun u64(self: *mut Self) -> u64 {
        const low = self.word() as u64;
        return low | (self.word() as u64 << 32);
    }

    /// A number from 0 up to `n - 1`, each as likely as the others. The
    /// program stops for 0, which leaves no number.
    pub fun below(self: *mut Self, n: u64) -> u64 {
        if n == 0 {
            panic("below(0) has no number to give");
        }
        // Numbers past the last whole multiple of `n` would make the small
        // results more likely; they are drawn again.
        const limit = (0 as u64).wrapping_sub(n) % n;
        for {
            const x = self.u64();
            if x >= limit {
                return x % n;
            }
        }
    }

    /// A number from `low` to `high`, both included. The program stops when
    /// `low` is greater than `high`.
    pub fun between(self: *mut Self, low: i64, high: i64) -> i64 {
        if low > high {
            panic("between needs low <= high");
        }
        const span = (high as u64).wrapping_sub(low as u64);
        if span == 0xffffffffffffffff {
            return self.u64() as i64;
        }
        return (low as u64).wrapping_add(self.below(span + 1)) as i64;
    }

    /// A number from 0 up to, but without, 1.
    pub fun fraction(self: *mut Self) -> f64 {
        return (self.u64() >> 11) as f64 * 0.00000000000000011102230246251565;
    }

    /// `true` with probability `p`.
    pub fun chance(self: *mut Self, p: f64) -> bool { return self.fraction() < p; }

    /// Fills `bytes` with random bytes.
    pub fun fill(self: *mut Self, bytes: []mut u8) {
        var i: usize = 0;
        for i < bytes.len() {
            var w = self.word();
            var k = 0;
            for k < 4 and i < bytes.len() {
                bytes[i] = w as u8;
                w >>= 8;
                i += 1;
                k += 1;
            }
        }
    }

    /// Puts the elements of `items` in a random order.
    @[unsafe]
    pub fun shuffle![T](self: *mut Self, items: []mut T) {
        var i = items.len();
        for i > 1 {
            const j = self.below(i as u64) as usize;
            i -= 1;
            if i != j {
                const a = items[i].&mut as RawPtr;
                const b = items[j].&mut as RawPtr;
                const held = ptr_read![T](a);
                ptr_write![T](a, ptr_read![T](b));
                ptr_write![T](b, move held);
            }
        }
    }

    /// One of the elements, or `None` for an empty slice.
    pub fun pick![T](self: *mut Self, items: []T) -> Option![*T] {
        if items.len() == 0 {
            return Option![*T].None;
        }
        return Option.Some(items[self.below(items.len() as u64) as usize].&);
    }

    /// Numbers from `low` to `high`, made one by one as a loop asks for them;
    /// without `count` there is no end, so the loop needs a `break`.
    pub fun numbers(self: *mut Self, low: i64, high: i64, count: i64 = -1) -> Numbers {
        return Numbers.{ rng: self, low: low, high: high, left: count };
    }
}

/// Random numbers for a loop: `for n <- rng.numbers(low: 1, high: 6) { ... }`.
pub struct Numbers {
    rng: *mut Random;
    low: i64;
    high: i64;
    left: i64; ///< Numbers still to give; -1 for no end.

    pub fun next(self: *mut Self) -> Option![i64] {
        if self.left == 0 {
            return Option![i64].None;
        }
        if self.left > 0 {
            self.left -= 1;
        }
        return Option.Some(self.rng.between(self.low, self.high));
    }
}
