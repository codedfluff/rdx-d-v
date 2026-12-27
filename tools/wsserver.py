"""A small server for tests: WebSocket at /, events (for EventSource) at /events.
What the WebSocket gets it sends back, but for a few words that make it do
something else (see talk). By itself: python tools/wsserver.py PORT [cert key]"""
import base64
import hashlib
import socketserver
import struct
import sys
import time


class Handler(socketserver.StreamRequestHandler):
    seen = []  # the heads of all requests

    def frame(self, op, data=b"", last=True):
        n = len(data)
        size = bytes([n]) if n < 126 else b"\x7e" + struct.pack(">H", n) if n < 65536 else b"\x7f" + struct.pack(">Q", n)
        self.wfile.write(bytes([op | (128 if last else 0)]) + size + data)

    def next(self):
        """A whole message: its parts may come one by one, with others (pings) between them."""
        while True:
            op, data, last = self.part()
            if op is None or op >= 8:
                return op, data
            if op:
                self.kind, self.so_far = op, b""
            self.so_far += data
            if last:
                return self.kind, self.so_far

    def part(self):
        head = self.rfile.read(2)
        if len(head) < 2:
            return None, b"", True
        n = head[1] & 127
        if not head[1] & 128:
            raise ValueError("a client has to mask")
        if n == 126:
            n = struct.unpack(">H", self.rfile.read(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self.rfile.read(8))[0]
        mask = self.rfile.read(4)
        data = self.rfile.read(n)
        return head[0] & 15, (int.from_bytes(data, "little") ^ int.from_bytes((mask * (n // 4 + 1))[:n], "little")).to_bytes(n, "little"), head[0] >> 7

    def handle(self):
        try:
            self.serve()
        except (OSError, ValueError):
            pass

    def serve(self):
        lines = []
        while True:
            line = self.rfile.readline(8192).decode("latin-1").rstrip("\r\n")
            if not line:
                break
            lines.append(line)
        if not lines:
            return
        path = lines[0].split(" ")[1]
        head = {k.strip().lower(): v.strip() for k, v in (x.split(":", 1) for x in lines[1:])}
        Handler.seen.append(dict(head, path=path))
        if path.startswith("/events"):
            return self.events(path, head)
        if path == "/no" or "sec-websocket-key" not in head:
            self.wfile.write(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
            return
        proof = base64.b64encode(hashlib.sha1((head["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        if path == "/liar":
            proof = proof[::-1]
        asked = [p.strip() for p in head.get("sec-websocket-protocol", "").split(",") if p.strip()]
        more = "Sec-WebSocket-Protocol: %s\r\n" % asked[-1] if asked else ""
        self.wfile.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\nSet-Cookie: socket=yes\r\n%s\r\n" % (proof, more)).encode())
        if path == "/hello":  # (in one piece with the greeting)
            self.frame(1, b"at once")
        self.talk(head)

    def talk(self, head):
        while True:
            op, data = self.next()
            if op is None:
                return
            word, _, rest = data.partition(b" ") if op == 1 else (b"", b"", b"")
            if op == 8:
                self.frame(8, data)
                return
            if op == 9:
                self.frame(10, data)
            elif word == b"close":  # close CODE REASON
                code, _, why = rest.partition(b" ")
                self.frame(8, struct.pack(">H", int(code)) + why)
                self.next()
                return
            elif word == b"pieces":  # in three frames, with a ping between them
                self.frame(1, b"one \xe2\x82", False)
                self.frame(9, b"there?")
                self.frame(0, b"\xac two ", False)
                self.frame(0, b"three")
                op, data = self.next()
                self.frame(1, b"pong: " + (data if op == 10 else b"none"))
            elif word == b"big":
                self.frame(2, bytes(i * 7 & 255 for i in range(256)) * (int(rest) // 256))
            elif word == b"many":
                for i in range(int(rest)):
                    self.frame(1, b"%d" % i)
            elif word == b"cut":  # gone without a word
                return
            elif word == b"wrong":  # against the rules
                self.frame(1, {b"text": b"\xff\xfe", b"bits": b""}.get(rest, b"")) if rest == b"text" else self.wfile.write(b"\xf1\x01a")
                self.next()
                return
            elif word == b"head":
                self.frame(1, head.get(rest.decode(), "-").encode())
            elif op in (1, 2):
                self.frame(op, data)

    def events(self, path, head):
        self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nAccess-Control-Allow-Origin: *\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n" if path != "/events-no" else b"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n")
        if path == "/events-no":
            return
        since = int(head.get("last-event-id", "0"))
        text = ": hello\nretry: 200\n\ndata: first\nid: %d\n\nevent: extra\ndata: two\ndata:  lines \u20ac\r\n\r\ndata: last" % (since + 1)
        for piece in (text[:20], text[20:47], text[47:], "\n", "\n"):
            data = piece.encode()
            self.wfile.write(b"%x\r\n%s\r\n" % (len(data), data))
            time.sleep(0.02)
        self.wfile.write(b"0\r\n\r\n")


def start(port=0, chain=None):
    import ssl
    import threading
    s = socketserver.ThreadingTCPServer(("127.0.0.1", port), Handler)
    if chain:
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        c.load_cert_chain(*chain)
        s.socket = c.wrap_socket(s.socket, server_side=True)
    s.daemon_threads = True
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


if __name__ == "__main__":
    start(int(sys.argv[1]), sys.argv[2:4])
    while True:
        time.sleep(100)
