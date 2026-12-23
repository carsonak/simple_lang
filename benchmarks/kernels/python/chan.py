"""Sends integers from one task to another through a channel of 256."""

import asyncio
import sys

size = int(sys.argv[1]) if len(sys.argv) > 1 else 3_000_000


async def send(queue):
    for i in range(size):
        await queue.put(i)


async def main():
    queue = asyncio.Queue(256)
    sender = asyncio.create_task(send(queue))
    total = 0
    for _ in range(size):
        total += await queue.get()
    await sender
    print(total)


asyncio.run(main())
