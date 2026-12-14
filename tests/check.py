"""Проверки через те же команды, которые студент запускает при защите."""
import os
import random
import statistics
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from http.server import ThreadingHTTPServer

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "examples"))
from site_fixture import Site

IMAGE, CRAWLER = [str(Path(p).resolve()) for p in sys.argv[1:3]]


def run(*args, ok=True, cwd=None):
    env = dict(os.environ, NO_PROXY="localhost,127.0.0.1", no_proxy="localhost,127.0.0.1")
    proc = subprocess.run(list(map(str, args)), capture_output=True, text=True, env=env, timeout=30, cwd=cwd)
    assert (proc.returncode == 0) == ok, (args, proc.stdout, proc.stderr)
    return proc.stdout


def image_tests(tmp):
    example = ROOT / "examples/input.ppm"
    target = tmp / "output.ppm"
    expected = b"P6\n3 1\n255\n" + bytes([0, 7, 255, 128, 7, 0, 255, 7, 128])
    for mode in ("seq", "local", "mutex"):
        for threads in (1, 2, 8):
            log = run(IMAGE, mode, threads, example, target)
            assert target.read_bytes() == expected
            assert all(f"Count {channel}: 3 / 3" in log for channel in "RGB")
    # Один работник делит код с unsafe, но при этом гонки нет.
    log = run(IMAGE, "unsafe", 1, example, target)
    assert "Unsafe demo:" in log
    assert target.read_bytes() == expected
    run(IMAGE, "seq", 1, example, target, "--literal")
    assert target.read_bytes().endswith(bytes([127, 7, 255, 255, 7, 127, 255, 7, 255]))
    src = tmp / "in.ppm"
    for channel in (10, 32, 35, 255):
        data = b"P6\n1 1\n255\n" + bytes([channel] * 3)
        src.write_bytes(data)
        run(IMAGE, "local", 4, src, target)
        assert target.read_bytes() == data
    src.write_bytes(b"P6\n1 1\n65535\n" + bytes.fromhex("ffff 8080 0000"))
    run(IMAGE, "seq", 1, src, target)
    assert target.read_bytes().endswith(bytes([255, 128, 0]))
    rng = random.Random(17)
    src.write_bytes(b"P6\n101 17\n255\n" + rng.randbytes(101 * 17 * 3))
    run(IMAGE, "seq", 1, src, target)
    reference = target.read_bytes()
    for mode in ("local", "mutex"):
        run(IMAGE, mode, 7, src, target)
        assert target.read_bytes() == reference
    for invalid in (b"P6\n2 1\n255\nabc", b"P3\n1 1\n255\n256 0 0", b"P3\n0 0\n255"):
        src.write_bytes(invalid)
        run(IMAGE, "seq", 1, src, target, ok=False)
    run(IMAGE, "local", 0, example, target, ok=False)
    run(IMAGE, "seq", 1, tmp / "absent", target, ok=False)
    run(IMAGE, "seq", 1, example, tmp, ok=False)
    if os.name == "nt":
        src.write_bytes(expected)
        import ctypes
        from ctypes import wintypes
        # CreateFileW без разрешения совместного доступа удерживает настоящий Windows-lock.
        create = ctypes.windll.kernel32.CreateFileW
        create.restype = wintypes.HANDLE
        create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                           wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        h = create(str(src), 0x80000000, 0, None, 3, 0, None)
        assert h != wintypes.HANDLE(-1).value
        try:
            run(IMAGE, "seq", 1, src, target, ok=False)
        finally:
            ctypes.windll.kernel32.CloseHandle(wintypes.HANDLE(h))


def web_tests(tmp, port):
    root = f"http://127.0.0.1:{port}"
    graph = tmp / "graph.tsv"

    def crawl(mode, depth=2, pages=50, workers=4, timeout=2000):
        log = run(CRAWLER, mode, root, depth, pages, workers, timeout, graph)
        return log, graph.read_text().replace(root, "")

    times = {"sync": [], "async": []}
    expected_edges = {("/", x) for x in ["/a", "/b", "/c", "/d", "/missing"]}
    expected_edges.update({("/a", "/"), ("/a", "/common"), ("/b", "/common"),
                           ("/c", "/c?q=1"), ("/d", "/common"), ("/common", "/a")})
    for _ in range(3):
        for mode in times:
            log, data = crawl(mode)
            vertices, edges = {}, set()
            for row in data.splitlines():
                fields = row.split("\t")
                if fields[0] == "V":
                    vertices[fields[2]] = (int(fields[1]), fields[3])
                else:
                    edges.add(tuple(fields[1:]))
            assert vertices == {x: (d, "HTTP 404" if x == "/missing" else "OK") for x, d in
                                [("/", 0), ("/a", 1), ("/b", 1), ("/c", 1), ("/d", 1),
                                 ("/missing", 1), ("/common", 2), ("/c?q=1", 2)]}, data
            assert edges == expected_edges, edges
            if mode == "sync":
                reference = data
            else:
                assert data == reference
                assert log.index(root + "/b |") < log.index(root + "/a |")
            times[mode].append(float(log.split("Elapsed ms: ")[1]))
    assert crawl("async", depth=0)[1].splitlines() == ["V\t0\t/\tOK"]
    assert crawl("async", pages=2)[1] == crawl("sync", pages=2)[1]
    assert sum(line.startswith("V\t") for line in crawl("async", pages=2)[1].splitlines()) == 2
    assert crawl("async", workers=1)[1] == reference
    assert "OK" not in next(s for s in crawl("async", timeout=30)[1].splitlines() if "\t/a\t" in s)
    print("Local crawl times, ms:", times)
    print("Speedup (median):", round(statistics.median(times["sync"]) / statistics.median(times["async"]), 2))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        image_tests(Path(work))
        demo = run(CRAWLER, "--demo", cwd=work)
        assert demo.count("Pages: 8") == 2, demo
        assert "Graphs are identical." in demo, demo
        graph = (Path(work) / "async.tsv").read_text().splitlines()
        assert sum(row.startswith("E\t") for row in graph) == 11
        with ThreadingHTTPServer(("127.0.0.1", 0), Site) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                web_tests(Path(work), server.server_port)
            finally:
                server.shutdown()
    print("All checks passed.")
