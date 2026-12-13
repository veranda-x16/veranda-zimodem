#!/usr/bin/env python3
"""A small internet radio station for AT+VMP3's tests (host/test_vmp3.py,
Veranda's gate radio): Icecast's and SHOUTcast's ways, from a folder of
MP3s (host/vmp3files.py's).

    vmp3serve.py DIR [--port N] [--portfile F] [--log F] [--fast]
                 [--metaint N] [--title-every S] [--burst BYTES]

  /<name>.mp3        the file, looped for ever, as a station: audio/mpeg,
                     icy-name; with "Icy-MetaData: 1" asked, icy-metaint N
                     (8192) and the metadata block every N bytes, its
                     StreamTitle changing every S seconds of audio (a list
                     with Polish letters in UTF-8 and a Latin-1 one); paced
                     at the file's bitrate after a first burst (64 KB), as
                     Icecast sends (--fast: as fast as it is read)
  /shout/<name>.mp3  the same answered "ICY 200 OK" (SHOUTcast 1)
  /drop/<name>.mp3   the same, the connection closed after 96 KB (each time)
  /<name>.pls        a PLS playlist naming /<name>.mp3 (audio/x-scpls)
  /<name>.m3u        an M3U naming it (audio/mpegurl)
  /go/<name>         a 302 to /<name>.pls
  /aac               audio/aac (not MP3)
  /live.m3u8         an HLS playlist (application/vnd.apple.mpegurl)
  anything else      404
Every request is logged (--log): "GET <path> icy=<0|1>" and how it ended.

MIT licence (see LICENSE.vpic)."""
import argparse
import os
import socket
import socketserver
import threading
import time

TITLES = [
    'Veranda Test Band - Tune in A minor'.encode(),
    'Ola Pióro - Łódź o świcie (żółć i jaźń)'.encode('utf-8'),
    'Café Müller - Señor Größe'.encode('latin-1'),
    "Tester's Choice - It's 'quoted'".encode(),
]

BR = {1: [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
      2: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]}


def kbps(b):
    for i in range(len(b) - 3):
        if b[i] == 0xFF and (b[i + 1] & 0xE6) == 0xE2:
            v = 1 if b[i + 1] & 0x08 else 2
            k = BR[v][b[i + 2] >> 4]
            if k:
                return k
    return 128


class H(socketserver.StreamRequestHandler):
    def log(self, s):
        a = self.server.args
        if a.log:
            with self.server.lock:
                with open(a.log, 'a') as f:
                    f.write(s + '\n')

    def handle(self):
        a = self.server.args
        try:
            line = self.rfile.readline(2048).decode('latin-1').strip()
            hdrs = {}
            while True:
                h = self.rfile.readline(2048).decode('latin-1').strip()
                if not h:
                    break
                if ':' in h:
                    k, v = h.split(':', 1)
                    hdrs[k.strip().lower()] = v.strip()
        except OSError:
            return
        parts = line.split()
        path = parts[1] if len(parts) > 1 else '/'
        icy = hdrs.get('icy-metadata') == '1'
        self.log('GET %s icy=%d ua=%s' % (path, icy, hdrs.get('user-agent', '')))
        host = hdrs.get('host', '127.0.0.1')
        w = self.wfile
        try:
            if path.startswith('/go/'):
                w.write(('HTTP/1.0 302 Found\r\nLocation: http://%s/%s.pls\r\nContent-Length: 0\r\n\r\n' % (host, path[4:])).encode())
            elif path.endswith('.pls'):
                body = ('[playlist]\r\nNumberOfEntries=1\r\nFile1=http://%s%s.mp3\r\nTitle1=Test\r\nLength1=-1\r\nVersion=2\r\n'
                        % (host, path[:-4])).encode()
                w.write(b'HTTP/1.0 200 OK\r\nContent-Type: audio/x-scpls\r\nContent-Length: %d\r\n\r\n' % len(body) + body)
            elif path.endswith('.m3u8'):
                body = b'#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\nseg1.aac\n'
                w.write(b'HTTP/1.0 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n\r\n' + body)
            elif path.endswith('.m3u'):
                body = ('#EXTM3U\n#EXTINF:-1,Test\nhttp://%s%s.mp3\n' % (host, path[:-4])).encode()
                w.write(b'HTTP/1.0 200 OK\r\nContent-Type: audio/mpegurl\r\n\r\n' + body)
            elif path == '/aac':
                w.write(b'HTTP/1.0 200 OK\r\nContent-Type: audio/aac\r\nicy-name: AAC station\r\n\r\n' + b'\xff\xf1' * 2000)
            elif path.endswith('.mp3'):
                self.station(path, icy)
            else:
                w.write(b'HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n')
        except OSError as e:
            self.log('END %s (%s)' % (path, e.__class__.__name__))

    def station(self, path, icy):
        a = self.server.args
        shout = path.startswith('/shout/')
        drop = path.startswith('/drop/')
        name = path.split('/')[-1]
        f = os.path.join(a.dir, name)
        if not os.path.isfile(f):
            self.wfile.write(b'HTTP/1.0 404 Not Found\r\n\r\n')
            return
        data = open(f, 'rb').read()
        rate = kbps(data) * 125
        mi = a.metaint
        head = (b'ICY 200 OK\r\n' if shout else b'HTTP/1.0 200 OK\r\n') + b'Content-Type: audio/mpeg\r\n' + \
            b'icy-name: Veranda Test Radio\r\nicy-br: %d\r\n' % (rate // 125) + \
            (b'icy-metaint: %d\r\n' % mi if icy else b'') + b'Cache-Control: no-cache\r\n\r\n'
        self.wfile.write(head)
        t0 = time.monotonic()
        sent = 0          # audio bytes
        pos = 0
        left = mi
        out = 0
        ti = -1
        while True:
            k = 1024
            chunk = bytearray()
            while k > 0:
                n = min(k, len(data) - pos)
                if icy:
                    n = min(n, left)
                chunk += data[pos:pos + n]
                pos = (pos + n) % len(data)
                k -= n
                sent += n
                if icy:
                    left -= n
                    if left == 0:
                        now = int(sent / rate / a.title_every) % len(TITLES)
                        if now != ti:
                            ti = now
                            m = b"StreamTitle='" + TITLES[now] + b"';StreamUrl='';"
                            m += b'\0' * (-len(m) % 16)
                            chunk += bytes([len(m) // 16]) + m
                        else:
                            chunk += b'\0'
                        left = mi
            self.wfile.write(bytes(chunk))
            out += len(chunk)
            if drop and out >= 96 * 1024:
                self.log('END %s dropped after %d' % (path, out))
                return
            if not a.fast and sent > a.burst:
                ahead = (sent - a.burst) / rate - (time.monotonic() - t0)
                if ahead > 0:
                    time.sleep(ahead)


class S(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    p = argparse.ArgumentParser()
    p.add_argument('dir')
    p.add_argument('--port', type=int, default=0)
    p.add_argument('--portfile')
    p.add_argument('--log')
    p.add_argument('--fast', action='store_true')
    p.add_argument('--metaint', type=int, default=8192)
    p.add_argument('--title-every', type=float, default=5.0)
    p.add_argument('--burst', type=int, default=65536)
    a = p.parse_args()
    s = S(('127.0.0.1', a.port), H)
    s.args = a
    s.lock = threading.Lock()
    if a.portfile:
        with open(a.portfile + '.tmp', 'w') as f:
            f.write(str(s.server_address[1]))
        os.replace(a.portfile + '.tmp', a.portfile)
    try:
        s.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
