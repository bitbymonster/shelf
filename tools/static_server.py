#!/usr/bin/env python3
"""A plain-HTTP static file server with Range (206), as GitHub Pages answers: static_server.py DIR [PORT]
(0.0.0.0, so JNext's ESP, which refuses loopback, can reach the LAN address). Logs each request."""
import os, re, sys
from http.server import BaseHTTPRequestHandler, HTTPServer

root = os.path.abspath(sys.argv[1])
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8080


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        p = os.path.normpath(os.path.join(root, self.path.lstrip("/")))
        if not p.startswith(root) or not os.path.isfile(p):
            self.send_error(404)
            return
        data = open(p, "rb").read()
        m = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        if m:
            lo = int(m.group(1))
            hi = min(int(m.group(2)) if m.group(2) else len(data) - 1, len(data) - 1)
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (lo, hi, len(data)))
        else:
            lo, hi = 0, len(data) - 1
            self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(hi - lo + 1))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Last-Modified", self.date_time_string(os.path.getmtime(p)))
        self.send_header("ETag", '"%x-%x"' % (int(os.path.getmtime(p)), len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            self.wfile.write(data[lo:hi + 1])
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s %s\n" % (self.address_string(), self.headers.get("Range", ""), fmt % args))


HTTPServer(("0.0.0.0", port), H).serve_forever()
