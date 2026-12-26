"""Serves www/ on this machine only, never cached, so a rebuilt wasm or an
edited page is what the next fetch gets. The app's sample songs are at
/songs/, from assets/songs, its English dictionary at /en-dict.txt, the icon at
/icon.png, and what draws the plugins' editors at /play/, from
carve-core/web/www: one copy of each in the repository. The site has the same
files at the same places (scripts/stage-web-app.py)."""

import http.server
import sys
from functools import partial
from pathlib import Path

HERE = Path(__file__).resolve().parent


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm", ".js": "text/javascript"}

    def translate_path(self, path):
        if path.startswith("/songs/"):
            return str(HERE.parent / "assets/songs" / Path(super().translate_path(path)).name)
        if path.startswith("/play/"):
            return str(HERE.parent / "carve-core/web/www" / Path(super().translate_path(path)).name)
        if path in ("/en-dict.txt", "/en-dict.LICENSE.txt"):
            return str(HERE.parent / "assets/voice" / path[1:])
        if path == "/icon.png":
            return str(HERE.parent / "website/img/favicon.png")
        return super().translate_path(path)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass  # the build's lines are the ones worth reading


class Server(http.server.ThreadingHTTPServer):
    # A page asks for all its modules at once, and each is a connection. Past
    # Python's own 5 waiting, some are refused and the page stays blank.
    request_queue_size = 64


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8770
    server = Server(("127.0.0.1", port), partial(Handler, directory=str(HERE / "www")))
    print(f"http://127.0.0.1:{port}/", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
