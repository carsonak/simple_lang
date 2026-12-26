//@ rule: warn.endless_loop
//@ flags: --deny-warnings

// Concrete endless loop inside an uninstantiated generic function is still caught.
fun bad_generic![T](x: T) {
    _ = move x;
    const k = 0;
    for k < 5 { //~ W0011
        println(k);
    }
}

fun main() {
    const i = 0;
    for i < 10 { //~ W0011
        println(i);
    }

    for var j = 0; j < 10; { //~ W0011
        println(j);
    }

    // Inner `break` only exits the inner loop, not the outer condition loop.
    const a = 0;
    const b = 5;
    for a < b { //~ W0011
        for _ <- 0..3 {
            break;
        }
    }

    // `continue` targeting this loop itself does not exit it.
    for a < b { //~ W0011
        continue;
    }

    :stay for a < b { //~ W0011
        continue :stay;
    }

    // `yield` inside an inner block expression does not leave the loop.
    for a < b { //~ W0011
        const v = { yield 1; };
        println(v);
    }
}
