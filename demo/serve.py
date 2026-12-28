"""Serves the built demo at http://localhost:8000/ (or the port given) and tells the browser not to keep an old build."""
import functools
import http.server
import os
import sys


class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


if __name__ == "__main__":
    dist = os.path.join(os.path.dirname(os.path.abspath(__file__)), "build", "dist")
    http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 8000), functools.partial(Handler, directory=dist)).serve_forever()
