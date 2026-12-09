"""Локальный HTTP-сайт для проверки краулера. Запуск: python examples/site_fixture.py"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import time

ROOT = """<a href="/a">A</a><a href="/b">B</a><a href="/dir/../b#top">B again</a>
<a href="/c">C</a><a href="/d">D</a><a href="/missing">404</a>
<a href="//example.org/outside">external</a>"""
PAGES = {"/": ROOT, "/a": '<a href="/common">common</a><a href="/">home</a>',
         "/b": '<a href="/common#x">common</a>', "/c": '<a href="?q=1">query</a>',
         "/c?q=1": "", "/d": '<base href="/folder/"><a href="../common">common</a>',
         "/common": '<a href="/a">cycle</a>'}
DELAYS = {"/a": .24, "/b": .05, "/c": .16, "/d": .10, "/missing": .10}


class Site(BaseHTTPRequestHandler):
    def do_GET(self):
        time.sleep(DELAYS.get(self.path, 0))
        data = PAGES.get(self.path, "missing").encode()
        self.send_response(200 if self.path in PAGES else 404)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    print("http://127.0.0.1:8765/   Ctrl+C to stop", flush=True)
    ThreadingHTTPServer(("127.0.0.1", 8765), Site).serve_forever()
