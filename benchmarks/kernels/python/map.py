"""Fills a hash map with integers and looks each of them up."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 2_000_000

numbers = {}
for i in range(size):
    numbers[i * 7919] = i

total = 0
for i in range(size):
    total += numbers.get(i * 7919, 0)

print(total)
