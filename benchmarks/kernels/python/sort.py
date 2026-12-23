"""Sorts random integers with the sort of the standard library."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 50_000

MASK = 0xFFFFFFFFFFFFFFFF
values = []
x = 88172645463325252
for _ in range(size):
    x ^= x << 13 & MASK
    x ^= x >> 7
    x ^= x << 17 & MASK
    values.append(x >> 1)

values.sort()
check = 0
for value in values:
    check = (check * 31 + value) & MASK

print(check)
