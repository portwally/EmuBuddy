#!/usr/bin/env python3
"""Runs test_hostcurl against a small web server on this computer.
   run_hostcurl.py <test_hostcurl> [an https address to try as well]
The check that a wrong certificate is refused needs the openssl program and is
left out without it."""
import http.server, os, shutil, ssl, subprocess, sys, tempfile, threading
from urllib.parse import urlsplit

class Handler(http.server.BaseHTTPRequestHandler):
    data = bytearray(b"0123456789 EmuBuddy")
    def log_message(self, *a):
        pass
    def answer(self, code, body=b""):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)
    def do_HEAD(self):
        self.answer(200, bytes(self.data))
    def do_GET(self):
        r = self.headers.get("Range")
        if r:
            a, b = r.split("=")[1].split("-")
            self.answer(206, bytes(self.data[int(a):int(b) + 1]))
        else:
            self.answer(200, bytes(self.data))
    def do_PUT(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        a = int(self.headers["Content-Range"].split()[1].split("-")[0])
        self.data[a:a + len(body)] = body
        self.answer(200)

def serve(context=None):
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    if context:
        s.socket = context.wrap_socket(s.socket, server_side=True)
        s.handle_error = lambda *a: None
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return str(s.server_address[1])

exe, failed = os.path.abspath(sys.argv[1]), 0
def run(*args):
    global failed
    print("--", *args, flush=True)
    failed += subprocess.run([exe, *args], timeout=60).returncode != 0

port = serve()
base = "http://127.0.0.1:" + port + "/"
run()
run("get", base, "EmuBuddy")
run("range", base, "4567")
run("put", base)
run("get", base, "wxyz456789")
run("socket", "127.0.0.1", port, "0")
if shutil.which("openssl"):
    with tempfile.TemporaryDirectory() as d:
        key, crt = os.path.join(d, "k.pem"), os.path.join(d, "c.pem")
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", crt,
                        "-days", "2", "-subj", "/CN=localhost"], check=True, capture_output=True)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(crt, key)
        run("refuse", "https://localhost:" + serve(ctx) + "/")
else:
    print("no openssl program: the certificate check was left out")
if len(sys.argv) > 2:
    run("get", sys.argv[2], "<")
    run("socket", urlsplit(sys.argv[2]).hostname, "443", "1")
print("all passed" if not failed else "%d FAILED" % failed)
sys.exit(1 if failed else 0)
