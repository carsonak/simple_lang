//@ rule: coroutine.same_result
//@ matrix: workers=1,4 level=0,1,2,3

fun pairs(rows: i64, columns: i64) -> i64 {
    yield;
    var sum = 1;
    for i <- 0..rows {
        for j <- 0..columns { sum += i * j + 1; }
        sum += 100;
    }
    return sum;
}

/// The inner loop runs `i` times, so not at all in the first round.
fun triangle(rows: i64) -> (i64, i64) {
    yield;
    var cells = 0;
    var last = -1;
    for i <- 0..rows {
        for j <- 0..i { cells += 1; last = i * 10 + j; }
    }
    return (cells, last);
}

fun first_product(n: i64, wanted: i64) -> i64 {
    yield;
    var at = -1;
    :rows for i <- 0..n {
        for j <- 0..n {
            if i * j == wanted { at = i * 1000 + j; break :rows; }
        }
    }
    return at;
}

/// Neither loop has a round, one of them has, or both have.
fun main() {
    for rows <- [0, 1, 3, 50] {
        for columns <- [0, 1, 4] {
            const t = cor pairs(rows, columns);
            println(f"pairs {rows} {columns}: {wait t} {pairs(rows, columns)}");
        }
    }
    for rows <- [0, 1, 2, 5] {
        const t = cor triangle(rows);
        const a = wait t;
        const b = triangle(rows);
        println(f"triangle {rows}: {a.0} {a.1}, {b.0} {b.1}");
    }
    for wanted <- [0, 42, 97] {
        const t = cor first_product(50, wanted);
        println(f"product {wanted}: {wait t} {first_product(50, wanted)}");
    }
}
