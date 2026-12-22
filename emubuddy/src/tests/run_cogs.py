#!/usr/bin/env python3
"""Runs test_cogs against servers on this computer: web, WebSocket, TCP, TLS.
   run_cogs.py <test_cogs> [an https address to try as well]
Without the openssl program the TLS checks are left out."""
import http.server, json, os, shutil, socket, socketserver, ssl, struct, subprocess, sys, tempfile, threading, time

def exactly(f, n):
    d = f.read(n)
    if len(d) < n:
        raise ConnectionError
    return d

def json_of(size):
    n = size - 8                        # {"s":""} around two-byte characters
    return b'{"s":"' + "\u00fc".encode() * (n // 2) + b'"}' + b" " * (n % 2)

class Web(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    count, lock = 0, threading.Lock()
    def setup(self):
        super().setup()
        with Web.lock:
            Web.count += 1
            self.number = Web.count
    def log_message(self, *a):
        pass
    def answer(self, code, body=b"", **headers):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        for k, v in headers.items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)
    def do_GET(self):
        p = self.path
        size = int(p.split("/")[2]) if p.count("/") == 2 and p.split("/")[2].isdigit() else 0
        if p == "/hello":
            self.answer(200, b"Hello, IIgs")
        elif p == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for part in b"one ", b"two ", b"three":
                self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
                self.wfile.flush()
                time.sleep(0.02)
            self.wfile.write(b"0\r\nX-Trailer: yes\r\n\r\n")
        elif p.startswith("/disk/"):
            self.get_blocks()
        elif p.startswith("/asked/"):
            self.answer(200, str(Web.asked.get(p[7:], 0)).encode())
        elif p.startswith("/lock/"):
            Web.locked = size == 1
            self.answer(200)
        elif p.startswith("/grow/"):
            DISKS[p[6:]] += bytes(512)
            self.answer(200)
        elif p.startswith("/range/"):       # a file that can be read from any place on
            r = self.headers.get("Range")
            a = int(r.split("=")[1].rstrip("-")) if r else 0
            if a >= size:
                self.answer(416, b"behind the end")
            else:
                self.answer(206 if r else 200, BIG[a:size], **{"Content-Range": "bytes %d-%d/%d" % (a, size - 1, size)} if r else {})
        elif p.startswith("/type/"):
            self.answer(200, b"sound", **{"Content-Type": p[6:]})
        elif p == "/until-close":
            self.send_response(200)
            self.end_headers()
            self.wfile.write(b"the end is the close")
            self.close_connection = True
        elif p == "/cut":
            self.send_response(200)
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"too short")
            self.close_connection = True
        elif p == "/echo":
            n = int(self.headers.get("Content-Length", 0))
            head = self.requestline + "\n" + "".join("%s: %s\n" % h for h in self.headers.items())
            self.answer(200, head.encode() + self.rfile.read(n))
        elif p == "/conn":
            self.answer(200, str(self.number).encode())
        elif p == "/slow":
            time.sleep(0.4)
            self.answer(200, b"slow")
        elif p.startswith("/silent"):       # only for a test_cogs built with a short SILENCE_MS
            if size:
                self.send_response(200)
                self.send_header("Content-Length", "100")
                self.end_headers()
                self.wfile.write(bytes(size))
            time.sleep(8)
            self.close_connection = True
        elif p == "/to-file":
            self.answer(302, b"ignore me", Location="file:///etc/hosts")
        elif p == "/json":
            self.answer(200, json.dumps({"current": {"temp": 54.2}, "list": [1, {"name": "Z\u00fcrich"}], "empty": ""}).encode())
        elif p.startswith("/json/"):
            self.answer(200, json_of(size))
        elif p.startswith("/big/"):
            self.answer(200, BIG[:size])
        elif p.startswith("/hop/"):
            self.answer(302, b"ignore me", Location="/hop/%d" % (size - 1) if size > 1 else "/hello")
        elif p.startswith("/ws") and self.headers.get("Upgrade") == "websocket":
            self.websocket()
        else:
            self.answer(404, b"no such page")
    do_HEAD = do_POST = do_GET
    def do_PUT(self):
        if self.path.startswith("/disk/"):
            self.put_blocks()
        else:
            self.do_GET()
    def disk(self):
        """/disk/<kind>/<image>. The kind says what the server is like:
           rw, ro: a share; plain: any web server; refuse: a share that then won't; whole: knows no ranges;
           moved: redirects to rw; signed: to an address that is good for two requests; slow; mute: falls
           silent on every second request for data"""
        kind, name = self.path.split("/")[2:4]
        with Web.lock:
            key = kind + "/" + name
            Web.asked[key] = Web.asked.get(key, 0) + 1
            n = Web.asked[key]
        return kind, name, n
    asked, locked = {}, False
    def get_blocks(self):
        kind, name, n = self.disk()
        if kind == "moved":
            return self.answer(302, Location="/disk/rw/" + name)
        if kind == "signed":
            return self.answer(302, Location="/disk/ticket%d/%s" % (n, name))
        if kind.startswith("ticket") and n > 2:
            return self.answer(403, b"too late")
        if name not in DISKS:
            return self.answer(404, b"no such disk")
        d = DISKS[name]
        a, b = 0, len(d) - 1
        r = self.headers.get("Range")
        if r:
            a, b = r.split("=")[1].split("-")
            a, b = int(a), min(int(b), len(d) - 1)
        if kind == "slow":
            time.sleep(0.4)
        if kind == "mute" and a and n % 2 == 0:
            time.sleep(6)
            self.close_connection = True
            return
        extra = {}
        if kind in ("rw", "refuse", "slow"):
            extra["X-CoGS-Writable"] = "0" if Web.locked else "1"
        elif kind == "ro":
            extra["x-cogs-writable"] = "0"
        if not r or kind == "whole":
            return self.answer(200, bytes(d), **extra)
        self.answer(206, bytes(d[a:b + 1]), **{"Content-Range": "bytes %d-%d/%d" % (a, b, len(d))}, **extra)
    def put_blocks(self):
        kind, name, n = self.disk()
        body = self.rfile.read(int(self.headers["Content-Length"]))
        if kind not in ("rw", "slow"):
            return self.answer(403, b"no")
        a, b = self.headers["Content-Range"].split()[1].split("/")[0].split("-")
        assert int(b) - int(a) + 1 == len(body) == 512
        assert self.headers["Content-Range"].startswith("bytes ") and self.headers["Content-Range"].endswith("/*")
        DISKS[name][int(a):int(b) + 1] = body
        self.answer(200, b"stored")
    def websocket(self):
        """Echoes in frames of its own sizes, with pings and pongs in between"""
        self.wfile.write(b"HTTP/1.1 101 Switching\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n")
        self.close_connection = True
        def put(op, d, fin=0x80):
            n = len(d)
            size = bytes([n]) if n < 126 else b"\x7e" + struct.pack(">H", n) if n < 2000 else b"\x7f" + struct.pack(">Q", n)
            self.wfile.write(bytes([fin | op]) + size + d)
        while True:
            a, b = exactly(self.rfile, 2)
            assert a & 0x80 and b & 0x80, "each frame is whole and masked"
            n = b & 0x7f
            if n == 126:
                n, = struct.unpack(">H", exactly(self.rfile, 2))
            mask = exactly(self.rfile, 4)
            d = bytes(c ^ mask[i & 3] for i, c in enumerate(exactly(self.rfile, n)))
            if a & 15 == 8:
                return
            if a & 15 == 10:
                assert d == b"are you there"
                continue
            put(9, b"are you there")
            put(2, d[:len(d) // 2], 0)          # in two parts, a pong between
            put(10, b"")
            put(0, d[len(d) // 2:])
            if d == b"bye":
                put(8, b"\x03\xe8")
                exactly(self.rfile, 2)
                return

class Echo(socketserver.BaseRequestHandler):
    def handle(self):
        while True:
            d = self.request.recv(65536)
            if not d:
                return
            if d == b"flood":
                while True:
                    self.request.sendall(bytes(65536))
            self.request.sendall(d)
            if d.endswith(b"reset"):        # no orderly close: a reset
                time.sleep(0.1)
                self.request.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("hh" if os.name == "nt" else "ii", 1, 0))
                self.request.close()
                return
            if d.endswith(b"goodbye") and isinstance(self.request, ssl.SSLSocket):
                try:
                    self.request.unwrap()   # TLS's own goodbye; "bye" goes without
                except OSError:
                    pass
                return
            if d.endswith(b"bye"):
                return

class Talk(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.sendall(BIG[:100000])

def blocks(n):                          # byte i of block b, as in test_cogs.c
    return bytes((b * 3 + b // 256 + i) & 255 for b in range(n) for i in range(512))

def twoimg(data, order=1, count=None, flags=0):
    n = len(data) // 512 if count is None else count
    return struct.pack("<4s4sHHIIIII", b"2IMG", b"test", 64, 1, order, flags, n, 64, len(data)) + bytes(32) + data

DISKS = {k: bytearray(v) for k, v in {
    "raw.po": blocks(300) + bytes(100), "a.2mg": twoimg(blocks(80)), "lies.2mg": twoimg(blocks(80), count=5000),
    "part.2mg": twoimg(blocks(80), count=70), "dos.2mg": twoimg(blocks(80), order=0),
    "locked.2mg": twoimg(blocks(80), flags=0x80000000), "tiny": b"x" * 100, "grow.po": blocks(100),
    "big.po": bytes(65536 * 512)}.items()}

BIG = bytes((i * 7 + i // 256) & 255 for i in range(2500000))

class Server(socketserver.ThreadingTCPServer):
    daemon_threads = allow_reuse_address = True
    request_queue_size = 100
    def handle_error(self, *a):
        if not isinstance(sys.exc_info()[1], OSError):
            super().handle_error(*a)

def serve(handler, context=None):
    s = Server(("127.0.0.1", 0), handler)
    if context:
        s.socket = context.wrap_socket(s.socket, server_side=True)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_address[1]

exe = os.path.abspath(sys.argv[1])
free = socket.socket()                  # a port where nobody listens. It must be closed:
free.bind(("127.0.0.1", 0))             # macOS does not refuse one that is only bound
nobody = free.getsockname()[1]
free.close()
tls = 0
if shutil.which("openssl"):
    with tempfile.TemporaryDirectory() as d:
        key, crt = os.path.join(d, "k.pem"), os.path.join(d, "c.pem")
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", crt,
                        "-days", "2", "-subj", "/CN=localhost"], check=True, capture_output=True)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(crt, key)
    tls = serve(Echo, ctx)
else:
    print("no openssl program: the TLS checks are left out")
ports = [serve(Web), serve(Echo), nobody, tls, serve(Talk)]
failed = subprocess.run([exe] + [str(p) for p in ports], timeout=300).returncode != 0
if len(sys.argv) > 2:
    failed |= subprocess.run([exe, "web", sys.argv[2]], timeout=60).returncode != 0
sys.exit(failed)
