"""Makes short texts with two numbers in them."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 5_000_000

total = 0
for i in range(size):
    text = f"item-{i}-{i * 3}"
    total += len(text)

print(total)
