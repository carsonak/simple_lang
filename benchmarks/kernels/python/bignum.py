"""Big numbers: pi by the Chudnovsky series, a harmonic sum, and a modular power."""

import sys
from decimal import Decimal, getcontext
from fractions import Fraction


def split(a, b):
    """Sums the terms a to b of the series as fractions, by halves."""
    if b - a == 1:
        if a == 0:
            return 1, 1, 13591409

        p = (6 * a - 5) * (2 * a - 1) * (6 * a - 1)
        q = a * a * a * 10939058860032000
        t = p * (13591409 + 545140134 * a)
        return p, q, -t if a % 2 == 1 else t

    mid = (a + b) // 2
    lp, lq, lt = split(a, mid)
    rp, rq, rt = split(mid, b)
    return lp * rp, lq * rq, lt * rq + lp * rt


def main():
    """Prints the start of each result."""
    terms = int(sys.argv[1]) if len(sys.argv) > 1 else 20000
    sys.set_int_max_str_digits(0)
    getcontext().prec = terms * 14
    _, q, t = split(0, terms)
    pi = Decimal(426880) * Decimal(10005).sqrt() * Decimal(q) / Decimal(t)
    last = terms // 10 if terms > 100 else 10
    h = sum((Fraction(1, k) for k in range(1, last + 1)), Fraction(0))
    p = (1 << 521) - 1
    mp = pow(65537, (1 << 256) + 17, p)
    head = f"{pi:.18f}"
    print(
        f"bignum terms={terms} pi_head={head} harmonic_num_bits={h.numerator.bit_length()} "
        f"mp_mod={mp % 1_000_000_007}"
    )


main()
