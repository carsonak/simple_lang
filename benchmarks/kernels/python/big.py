"""Adds numbers that get long: the Fibonacci numbers."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 100_000

a, b = 0, 1
for _ in range(size):
    a, b = b, a + b

print(b % 1_000_000_007)
