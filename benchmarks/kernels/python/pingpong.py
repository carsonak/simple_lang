"""Two tasks exchanging integers back and forth over two lockstep queues."""

import asyncio
import sys

SIZE = int(sys.argv[1]) if len(sys.argv) > 1 else 1_000_000


async def main() -> None:
    """Runs SIZE ping-pong round trips and prints the sum."""
    ping: asyncio.Queue[int] = asyncio.Queue(maxsize=1)
    pong: asyncio.Queue[int] = asyncio.Queue(maxsize=1)

    async def ponger() -> None:
        for _ in range(SIZE):
            v = await ping.get()
            await pong.put(v + 1)

    peer = asyncio.create_task(ponger())
    total = 0
    for i in range(SIZE):
        await ping.put(i)
        total += await pong.get()

    await peer
    print(total)


asyncio.run(main())
