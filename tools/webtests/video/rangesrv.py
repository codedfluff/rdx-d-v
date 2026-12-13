"""A small file server with Range, for the video pages: rangesrv.py PORT FOLDER"""
import http.server, os, re, sys, functools
class H(http.server.SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        path = self.translate_path(self.path)
        r = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        if not r or not os.path.isfile(path): return super().do_GET()
        size = os.path.getsize(path); a = int(r[1]); b = min(int(r[2] or size), size - 1)
        if a >= size:
            self.send_response(416); self.send_header("Content-Length", "0"); self.end_headers(); return
        with open(path, "rb") as f: f.seek(a); data = f.read(b - a + 1)
        self.send_response(206); self.send_header("Content-Type", self.guess_type(path)); self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Range", f"bytes {a}-{b}/{size}"); self.send_header("Accept-Ranges", "bytes"); self.end_headers(); self.wfile.write(data)
http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), functools.partial(H, directory=sys.argv[2])).serve_forever()
