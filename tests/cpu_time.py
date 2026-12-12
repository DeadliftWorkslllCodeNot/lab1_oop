"""Замер гистограммы и сверка результатов с последовательным эталоном."""
from pathlib import Path
import random
import statistics
import subprocess
import sys
import tempfile

SIDE = 2048
PIXELS = SIDE * SIDE
RUNS = 3


def measure(executable, mode, workers, src, dst, reference):
    times = []
    matches = 0
    for _ in range(RUNS):
        log = subprocess.check_output(
            [executable, mode, str(workers), src, dst], text=True
        )
        times.append(float(log.split("Histogram ms: ")[1].splitlines()[0]))
        totals_match = all(f"Count {c}: {PIXELS} / {PIXELS}" in log for c in "RGB")
        if totals_match and dst.read_bytes() == reference:
            matches += 1
    return statistics.median(times), matches


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        src, dst = Path(work) / "in.ppm", Path(work) / "out.ppm"
        header = f"P6\n{SIDE} {SIDE}\n255\n".encode()
        # 16 яркостей на канал провоцируют конкуренцию за общие счётчики.
        pixels = bytes(value & 0xF0 for value in random.Random(17).randbytes(PIXELS * 3))
        src.write_bytes(header + pixels)
        subprocess.check_output([sys.argv[1], "seq", "1", src, dst])
        reference = dst.read_bytes()
        print(f"{'Mode':<8} {'Workers':>7} {'Median ms':>10} {'Speedup':>8} {'Matches':>8}")
        for mode in ("seq", "unsafe", "mutex", "local"):
            for workers in ((1,) if mode == "seq" else (1, 2, 4)):
                median, matches = measure(sys.argv[1], mode, workers, src, dst, reference)
                if mode == "seq":
                    baseline = median
                print(f"{mode:<8} {workers:>7} {median:>10.3f} "
                      f"{baseline / median:>7.2f}x {matches:>5}/{RUNS}")
