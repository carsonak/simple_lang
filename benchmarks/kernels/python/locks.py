"""100 tasks contending on one asyncio.Lock for short critical sections."""

import asyncio
import sys

SIZE = int(sys.argv[1]) if len(sys.argv) > 1 else 1_000_000
NUM_TASKS = 100


async def main() -> None:
    """Runs SIZE lock-protected increments across 100 tasks."""
    lock = asyncio.Lock()
    counter = 0
    base, rem = divmod(SIZE, NUM_TASKS)

    async def worker(iters: int) -> None:
        nonlocal counter
        for _ in range(iters):
            async with lock:
                counter += 1

    tasks = [asyncio.create_task(worker(base + (1 if i < rem else 0))) for i in range(NUM_TASKS)]
    await asyncio.gather(*tasks)
    print(counter)


asyncio.run(main())
