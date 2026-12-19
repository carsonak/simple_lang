/// @file std/json/json_test.sl
/// @brief Tests of reading, writing, and deriving JSON.

import std.collections;

fun again(src: str) -> String {
    return match parse(src) {
        Result.Ok(doc) => encode(doc.&).unwrap_or(String("not written")),
        Result.Err(e) => f"error at {e.pos}",
    };
}

@[test]
fun documents_survive_a_round_trip() {
    for src <- ["null", "[1,[],{}]", "{\"a\":{\"b\":[{}]}}", "-9223372036854775809",
                "[0.1,1e-07,true,false]", "\"tab\\t quote\\\" \\\\ ü\""] {
        assert(again(src) == src);
    }
    assert(again(" { \"a\" : [ 1 , 2 ] } ") == "{\"a\":[1,2]}");
    assert(again("\"\\u00fc\\ud83d\\ude00\"") == "\"ü😀\"");
}

@[test]
fun errors_say_where_they_are() {
    assert(again("") == "error at 0");
    assert(again("[1,]") == "error at 3");
    assert(again("{\"a\" 1}") == "error at 5");
    assert(again("[1] 2") == "error at 4");
}

@[test]
fun values_of_many_types_are_written() {
    // Structs of std are never derived; those of programs are tested elsewhere.
    var names = collections.Vec![String]();
    names.push(String("a \"b\""));
    const some: Option![f64] = Option.Some(0.5);
    const none: Option![f64] = Option.None;
    assert(encode((1, move names, some, none, [true, false], ())).unwrap_or(String()) ==
           "[1,[\"a \\\"b\\\"\"],0.5,null,[true,false],null]");
}

@[test]
fun values_are_reached_by_key_and_index() {
    const doc = match parse("{\"list\":[10,20.5,\"x\"]}") {
        Result.Ok(d) => move d,
        Result.Err(_) => panic("not parsed"),
    };
    const list = match doc.get("list") { Option.Some(l) => l, Option.None => panic("no list") };
    const number = match list.at(0) { Option.Some(v) => v.as_i64().unwrap_or(-1), Option.None => -2 };
    assert(number == 10);
    assert(list.at(3).is_none() and doc.get("other").is_none() and doc.at(0).is_none());
}

@[test]
fun long_strings_cross_the_read_buffer() {
    // Past the reader's 4096 bytes, with an escape and a control character on
    // the edge of a buffer.
    var s = String();
    for _ <- 0..4094 { s.push_str("a"); }
    const escaped = f"\"{s}\\n\\u00fcb\"";
    assert(again(escaped[..]) == f"\"{s}\\nüb\"");
    const raw = f"[\"{s}x\ny\"]";
    assert(again(raw[..]) == "error at 4098");
}
