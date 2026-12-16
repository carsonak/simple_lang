import std.env;

/// The size on the command line, or `usual`.
pub fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => number(text),
        Option.None => usual,
    };
}
