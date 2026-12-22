#!/usr/bin/env python3
"""RFC 6455 test server for webapi_unit (stdlib only): ws_server.py [--port N] [--host H].

Prints "PORT <n>" once it listens and exits when stdin reaches EOF (like tools/http_test_server.py). The request path
picks the behaviour; every path that accepts the upgrade then echoes (text, binary, ping -> pong, close -> close):
  /echo  /headers (first message: the request headers as JSON)  /proto?select=x  /proto-bad  /ext  /badaccept  /noupgrade
  /reject?code=403  /slow?ms=300  /on-open?text=hi  /server-close?code=4001&reason=bye  /server-drop  /ping
  /fragments  /burst?n=100&size=1000  /ignore-close  /close-on-text (text "close:NNNN:why" makes the server close)
  /push?ms=20&n=500 (texts "p0", "p1", ... that far apart; ms=0: as fast as possible)  /tiny?n=1000 (empty texts, "end")
  /ping-flood?n=100000 (Pings of 125 bytes without reading, then "done")  /close-noread (Close, then never reads)
  /bad?kind=masked|rsv|opcode|badutf8|ctrl-frag|big-ctrl|close1|closecode|closeutf8|nonminimal|toobig|cont|interleave|partial|fragutf8
"""
import argparse, base64, hashlib, json, os, socketserver, struct, sys, threading, time
from urllib.parse import parse_qs, urlsplit

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def frame(op, payload=b"", fin=True, rsv=0, masked=False, form=None):
    """One server frame; `form` forces the length encoding (7, 16 or 64 bits) to build non-minimal lengths."""
    n = len(payload)
    out = bytes([(0x80 if fin else 0) | rsv << 4 | op])
    form = form or (7 if n < 126 else 16 if n < 65536 else 64)
    mask_bit = 0x80 if masked else 0
    out += bytes([mask_bit | n]) if form == 7 else bytes([mask_bit | 126]) + struct.pack(">H", n) if form == 16 else bytes([mask_bit | 127]) + struct.pack(">Q", n)
    return out + (b"\0\0\0\0" if masked else b"") + payload


def close_frame(code=None, reason=b""):
    return frame(8, b"" if code is None else struct.pack(">H", code) + reason)


class Closed(Exception):
    pass


class Handler(socketserver.BaseRequestHandler):
    def read(self, n):
        data = b""
        while len(data) < n:
            chunk = self.request.recv(n - len(data))
            if not chunk:
                raise Closed()
            data += chunk
        return data

    def read_frame(self):
        b0, b1 = self.read(2)
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", self.read(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self.read(8))[0]
        key = self.read(4) if b1 & 0x80 else b"\0\0\0\0"
        data = bytearray(self.read(n))
        for i in range(n):
            data[i] ^= key[i & 3]
        return bool(b0 & 0x80), b0 & 0x0F, bytes(data), bool(b1 & 0x80)

    def send(self, data):
        self.request.sendall(data)

    def handle(self):
        self.request.settimeout(30)
        try:
            self.serve()
        except (Closed, OSError):
            pass

    def serve(self):
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.request.recv(4096)
            if not chunk or chunk[0] == 0x16:  # nothing, or a TLS ClientHello (a wss: client on this plain port)
                return
            head += chunk
        lines = head.split(b"\r\n\r\n")[0].decode("latin-1").split("\r\n")
        parts = urlsplit(lines[0].split(" ")[1])
        q = {k: v[0] for k, v in parse_qs(parts.query).items()}
        headers = {}
        for line in lines[1:]:
            name, _, value = line.partition(":")
            headers.setdefault(name.strip().lower(), []).append(value.strip())
        path = parts.path
        key = headers.get("sec-websocket-key", [""])[0]
        accept = base64.b64encode(hashlib.sha1(key.encode() + GUID).digest()).decode()
        if path == "/reject":
            return self.send(("HTTP/1.1 %s Nope\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" % q.get("code", "403")).encode())
        if path == "/slow":
            time.sleep(int(q.get("ms", "300")) / 1000)
        extra = ""
        if path == "/proto":
            offered = [p.strip() for p in ",".join(headers.get("sec-websocket-protocol", [])).split(",") if p.strip()]
            pick = q.get("select") or (offered[0] if offered else "")
            extra = "Sec-WebSocket-Protocol: %s\r\n" % pick if pick else ""
        elif path == "/proto-bad":
            extra = "Sec-WebSocket-Protocol: not-offered\r\n"
        elif path == "/ext":
            extra = "Sec-WebSocket-Extensions: permessage-deflate\r\n"
        elif path == "/two-proto":
            extra = "Sec-WebSocket-Protocol: a\r\nSec-WebSocket-Protocol: b\r\n"
        if path == "/badaccept":
            accept = "AAAAAAAAAAAAAAAAAAAAAAAAAAA="
        upgrade = "" if path == "/noupgrade" else "Upgrade: websocket\r\n"
        self.send(("HTTP/1.1 101 Switching Protocols\r\n%sConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n%sSet-Cookie: wsc=1; Path=/\r\n\r\n"
                   % (upgrade, accept, extra)).encode())
        if path in ("/noupgrade", "/badaccept", "/ext", "/proto-bad", "/two-proto"):
            return self.request.recv(1)  # the client is expected to drop the connection
        self.behave(path, q, headers)

    def behave(self, path, q, headers):
        if path == "/headers":
            self.send(frame(1, json.dumps(headers).encode()))
        elif path == "/on-open":
            self.send(frame(1, q.get("text", "hi").encode()))
        elif path == "/server-close":
            self.send(close_frame(int(q.get("code", "1000")), q.get("reason", "").encode()))
            while True:  # wait for the client's Close, then the TCP close is ours
                if self.read_frame()[1] == 8:
                    return
        elif path == "/server-drop":
            return
        elif path == "/ping":
            self.send(frame(9, b"hi"))
        elif path == "/fragments":
            self.send(frame(1, b"Hel", fin=False) + frame(9, b"mid") + frame(0, b"lo ", fin=False) + frame(0, "Wörld".encode()))
            self.send(frame(2, b"\x01\x02", fin=False) + frame(0, b"\x03\x04"))
        elif path == "/burst":
            for i in range(int(q.get("n", "100"))):
                self.send(frame(1, (("m%d:" % i) + "x" * int(q.get("size", "1000"))).encode()))
        elif path == "/push":
            for i in range(int(q.get("n", "500"))):
                self.send(frame(1, b"p%d" % i))
                if int(q.get("ms", "20")):
                    time.sleep(int(q.get("ms", "20")) / 1000)
        elif path == "/tiny":
            n = int(q.get("n", "1000"))
            for i in range(0, n, 1000):
                self.send(frame(1) * min(1000, n - i))
            self.send(frame(1, b"end"))
        elif path == "/ping-flood":
            batch = frame(9, b"x" * 125) * 1000
            for i in range(int(q.get("n", "100000")) // 1000):
                self.send(batch)
            self.send(frame(1, b"done"))
            while self.read_frame()[1] != 8:  # the Pongs, now that they are read
                pass
            return self.send(close_frame(1000))
        elif path == "/close-noread":
            time.sleep(0.3)  # let the client fill the socket
            self.send(close_frame(1000))
            time.sleep(10)
            return
        elif path == "/bad":
            return self.bad(q["kind"])
        self.echo(path)

    def echo(self, path):
        message, opcode = b"", 1
        while True:
            fin, op, data, masked = self.read_frame()
            if op in (1, 2):
                opcode, message = op, data
            elif op == 0:
                message += data
            if op in (0, 1, 2) and fin:
                if path == "/close-on-text" and opcode == 1 and message.startswith(b"close:"):
                    _, code, why = message.decode().split(":", 2)
                    self.send(close_frame(int(code), why.encode()))
                else:
                    self.send(frame(opcode, message))
            elif op == 9:
                self.send(frame(10, data))
            elif op == 10:
                self.send(frame(1, b"pong:" + data))
            elif op == 8:
                if path != "/ignore-close":
                    self.send(close_frame(struct.unpack(">H", data[:2])[0] if len(data) >= 2 else None, data[2:]))
                    return
                time.sleep(3)
                return

    def bad(self, kind):
        frames = {
            "masked": frame(1, b"hi", masked=True), "rsv": frame(1, b"hi", rsv=4), "opcode": frame(3, b"hi"),
            "badutf8": frame(1, b"\xff\xfe"), "ctrl-frag": frame(9, b"x", fin=False), "big-ctrl": frame(9, b"x" * 126),
            "close1": frame(8, b"\x03"), "closecode": close_frame(1004), "closeutf8": close_frame(1000, b"\xc0\x80"),
            "nonminimal": frame(1, b"hello", form=16), "toobig": bytes([0x82, 127]) + struct.pack(">Q", 1 << 40),
            "cont": frame(0, b"x"), "interleave": frame(1, b"a", fin=False) + frame(1, b"b"), "partial": frame(1, b"ab\xe2\x82"),
            "fragutf8": frame(1, b"a\xe2\x82", fin=False) + frame(0, b"zz"),
        }
        self.send(frames[kind])
        try:  # the client must fail the connection: its Close frame (code 1002 etc.) and then EOF
            while self.read_frame()[1] != 8:
                pass
        except Closed:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--host", default="127.0.0.1")
    a = ap.parse_args()
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    server = socketserver.ThreadingTCPServer((a.host, a.port), Handler)
    server.daemon_threads = True
    print("PORT %d" % server.server_address[1], flush=True)
    threading.Thread(target=lambda: (sys.stdin.read(), os._exit(0)), daemon=True).start()
    server.serve_forever()


if __name__ == "__main__":
    main()
