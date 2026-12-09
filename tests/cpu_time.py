"""Сравнение времени построения гистограммы, по три замера на конфигурацию."""
from pathlib import Path
import random
import statistics
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as work:
    src, dst = Path(work) / "in.ppm", Path(work) / "out.ppm"
    src.write_bytes(b"P6\n2048 2048\n255\n" + random.Random(17).randbytes(2048 * 2048 * 3))
    for mode in ("seq", "local", "mutex"):
        for n in ((1,) if mode == "seq" else (1, 2, 4)):
            times = []
            for _ in range(3):
                log = subprocess.check_output([sys.argv[1], mode, str(n), src, dst], text=True)
                times.append(float(log.split("Histogram ms: ")[1].splitlines()[0]))
            print(mode, n, round(statistics.median(times), 3), "ms")
