"""vchipserve: a small HTTP/1.1 server for VCHIP's tests and Veranda's gate
radio: a folder's files, with Range (bytes=a-b, bytes=a-, bytes=-n), and a
log of every request (its path, its Range, its User-Agent, the answer).

    python3 vchipserve.py DIR [--port N] [--log FILE] [--norange] [--badsuffix] [--portfile FILE]

--port 0 (the default) takes a free port; the port is printed (and
written to --portfile). --norange answers 200 with the whole file to a
Range, as a server without it would. --badsuffix answers as vgmrips.net's server
does: a suffix Range (bytes=-n) is labelled bytes 0-n, and every Range's
body runs from its start to the file's end, chunked, whatever its end.
Log lines:

    GET <path> range=<Range or -> ua=<User-Agent> -> <status> <bytes>

MIT licence (see LICENSE.vpic)."""
import argparse
import http.server
import os
import re
import sys
import threading
import urllib.parse


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir')
    ap.add_argument('--port', type=int, default=0)
    ap.add_argument('--log')
    ap.add_argument('--norange', action='store_true')
    ap.add_argument('--badsuffix', action='store_true')
    ap.add_argument('--portfile')
    a = ap.parse_args()
    root = os.path.abspath(a.dir)
    lock = threading.Lock()
    logf = open(a.log, 'a', buffering=1) if a.log else None

    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, *args):
            pass

        def note(self, st, n):
            if logf:
                with lock:
                    logf.write('GET %s range=%s ua=%s -> %d %d\n' % (
                        self.path, self.headers.get('Range', '-'), self.headers.get('User-Agent', '-'), st, n))

        def do_GET(self):
            path = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path)
            f = os.path.normpath(os.path.join(root, path.lstrip('/')))
            if not f.startswith(root + os.sep) or not os.path.isfile(f):
                body = b'not found\n'
                self.send_response(404)
                self.send_header('Content-Length', str(len(body)))
                self.send_header('Connection', 'close')
                self.end_headers()
                self.wfile.write(body)
                self.note(404, len(body))
                return
            data = open(f, 'rb').read()
            n = len(data)
            rg = self.headers.get('Range')
            m = re.match(r'bytes=(\d*)-(\d*)$', rg.strip()) if rg and not a.norange else None
            if m and (m.group(1) or m.group(2)):
                if m.group(1):
                    s = int(m.group(1))
                    e = int(m.group(2)) if m.group(2) else n - 1
                elif a.badsuffix:
                    s = 0
                    e = int(m.group(2))
                else:
                    s = max(0, n - int(m.group(2)))
                    e = n - 1
                e = min(e, n - 1)
                if s > e:
                    self.send_response(416)
                    self.send_header('Content-Range', 'bytes */%d' % n)
                    self.send_header('Content-Length', '0')
                    self.send_header('Connection', 'close')
                    self.end_headers()
                    self.note(416, 0)
                    return
                part = data[s:] if a.badsuffix else data[s:e + 1]
                st = 206
                self.send_response(206)
                self.send_header('Content-Range', 'bytes %d-%d/%d' % (s, e, n))
                self.send_header('Accept-Ranges', 'bytes')
            else:
                part = data
                st = 200
                self.send_response(200)
                if not a.norange:
                    self.send_header('Accept-Ranges', 'bytes')
            self.send_header('Content-Type', 'application/octet-stream')
            chunked = a.badsuffix and st == 206
            if chunked:
                self.send_header('Transfer-Encoding', 'chunked')
            else:
                self.send_header('Content-Length', str(len(part)))
            self.send_header('Connection', 'close')
            self.end_headers()
            try:
                if chunked:
                    for i in range(0, len(part), 4096):
                        c = part[i:i + 4096]
                        self.wfile.write(b'%x\r\n' % len(c) + c + b'\r\n')
                    self.wfile.write(b'0\r\n\r\n')
                else:
                    self.wfile.write(part)
            except (BrokenPipeError, ConnectionResetError):
                pass
            self.note(st, len(part))

    srv = http.server.ThreadingHTTPServer(('127.0.0.1', a.port), H)
    port = srv.server_address[1]
    print(port, flush=True)
    if a.portfile:
        with open(a.portfile, 'w') as pf:
            pf.write('%d\n' % port)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    sys.exit(main())
