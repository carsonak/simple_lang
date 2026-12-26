"""Many tasks parked simultaneously waiting for one event; measures peak RSS."""

import asyncio
import sys

# Default 100,000 for Python (1,000,000 for compiled languages); prints fixed sentinel "ok".
SIZE = int(sys.argv[1]) if len(sys.argv) > 1 else 100_000


async def main() -> None:
    """Spawns SIZE tasks blocked on one Event, then releases and joins them."""
    gate = asyncio.Event()
    started = 0

    async def waiter() -> None:
        nonlocal started
        started += 1
        await gate.wait()

    tasks = [asyncio.create_task(waiter()) for _ in range(SIZE)]
    while started < SIZE:
        await asyncio.sleep(0)

    await asyncio.sleep(0)
    gate.set()
    await asyncio.gather(*tasks)
    print("ok")


asyncio.run(main())
