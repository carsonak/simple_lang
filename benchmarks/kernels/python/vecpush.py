"""Grows a list of a million integers, again and again."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 100

total = 0
for _ in range(size):
    values = []
    for i in range(1_000_000):
        values.append(i)

    total += len(values)

print(total)
