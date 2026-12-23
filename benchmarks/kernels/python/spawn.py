"""Starts tasks one after the other and waits for the result of each."""

import asyncio
import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 500_000


async def double(i):
    """What each task does."""
    return i * 2


async def main():
    """Starts the tasks and adds up their results."""
    total = 0
    for i in range(size):
        total += await asyncio.create_task(double(i))

    print(total)


asyncio.run(main())
