"""Fan-out / fan-in: 1 producer, 100 workers, and 1 collector over bounded queues."""

import asyncio
import sys

SIZE = int(sys.argv[1]) if len(sys.argv) > 1 else 1_000_000
WORKERS = 100


async def main() -> None:
    """Fans SIZE values across 100 workers and prints their transformed sum."""
    jobs: asyncio.Queue[int | None] = asyncio.Queue(maxsize=256)
    results: asyncio.Queue[int | None] = asyncio.Queue(maxsize=256)

    async def producer() -> None:
        for i in range(SIZE):
            await jobs.put(i)

        for _ in range(WORKERS):
            await jobs.put(None)

    async def worker() -> None:
        while True:
            v = await jobs.get()
            if v is None:
                break

            await results.put(v * 2 + 1)

    async def run_workers() -> None:
        tasks = [asyncio.create_task(worker()) for _ in range(WORKERS)]
        await asyncio.gather(*tasks)
        await results.put(None)

    prod_task = asyncio.create_task(producer())
    pool_task = asyncio.create_task(run_workers())

    total = 0
    while True:
        v = await results.get()
        if v is None:
            break

        total += v

    await prod_task
    await pool_task
    print(total)


asyncio.run(main())
