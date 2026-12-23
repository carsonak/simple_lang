"""Adds up a million integers, again and again, after changing one."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 1000

values = []
for i in range(1_000_000):
    values.append(i)

total = 0
for round_ in range(size):
    values[round_ % 1000] = round_ * 3
    total += sum(values) ^ round_

print(total)
