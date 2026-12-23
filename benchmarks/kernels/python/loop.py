"""Integer arithmetic in a loop, each step of which needs the one before."""

import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 500_000_000

acc = 88172645463325252
for i in range(size):
    acc = ((acc ^ (acc >> 13)) * 0xBF58476D1CE4E5B9 + i) & 0xFFFFFFFFFFFFFFFF

print(acc)
