"""Bounded worker pool: producer -> dispatcher -> semaphore-limited workers -> collector."""

import asyncio
import sys

MASK64 = (1 << 64) - 1
NUM_TASKS = int(sys.argv[1]) if len(sys.argv) > 1 else 10_000
CONCURRENCY = 64


async def main() -> None:
    """Runs the bounded worker pool and prints checksums."""
    jobs: asyncio.Queue[tuple[int, int] | None] = asyncio.Queue(maxsize=256)
    results: asyncio.Queue[tuple[int, int] | None] = asyncio.Queue(maxsize=256)
    sem = asyncio.Semaphore(CONCURRENCY)
    checksum = 0

    async def run_worker(item_id: int, rounds: int) -> None:
        nonlocal checksum
        async with sem:
            acc = (item_id * 0x9E3779B97F4A7C15) & MASK64
            for _ in range(rounds):
                acc = ((acc ^ (acc >> 13)) * 0xBF58476D1CE4E5B9) & MASK64

            checksum = (checksum + acc) & MASK64
            await results.put((item_id, acc))

    async def producer() -> None:
        for i in range(NUM_TASKS):
            await jobs.put((i, 16))

        await jobs.put(None)

    async def dispatcher() -> int:
        dispatched = 0
        workers: list[asyncio.Task[None]] = []
        while True:
            item = await jobs.get()
            if item is None:
                break

            dispatched += 1
            workers.append(asyncio.create_task(run_worker(item[0], item[1])))

        await asyncio.gather(*workers)
        await results.put(None)
        return dispatched

    prod_task = asyncio.create_task(producer())
    disp_task = asyncio.create_task(dispatcher())

    received = 0
    xor_fold = 0
    while True:
        pair = await results.get()
        if pair is None:
            break

        item_id, h = pair
        xor_fold ^= h ^ item_id
        received += 1

    await prod_task
    dispatched = await disp_task
    print(f"coro dispatched={dispatched} tasks={received} checksum={checksum:x} xor={xor_fold:x}")


asyncio.run(main())
