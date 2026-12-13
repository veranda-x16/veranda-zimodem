#!/usr/bin/env python3
"""VFILE: the X16's side in Python, for the tests on a PC (test_vfile.py):
what Veranda File Share does (the AT commands, the rate tried and fallen
back from, the frames, each operation), with a folder of the PC as the SD
card. It talks to host/vfile's stand-in for the card over its serial socket.

    python3 vfilex16.py <serial port> <card folder> [--pin 123456] [--rates 460800,230400,115200]
                        [--maxpay 1024] [--noise N] [--seconds S]

Prints "X16 READY <rate> <ip> <port> <maxpay>" once the session is on, and
"X16 END" when it is over. Copyright (c) 2026 Marcin Spoczynski. MIT
licence (LICENSE.vpic).
"""
import os
import socket
import struct
import sys
import time
import zlib

OK, ENOTFOUND, EEXISTS, EBADPATH, EPROTECTED, ECARD, ECRC, EABORTED, ENOTEMPTY, EFULL, ETOOLONG, EBUSY, ENOTDIR, ISDIR = range(14)
TEMP = '~SHARE.TMP'


def frame(t, seq, payload=b''):
    body = bytes([ord(t), seq]) + struct.pack('<H', len(payload)) + payload
    return b'V' + body + struct.pack('<I', zlib.crc32(body))


class Link:
    def __init__(self, port, noise=0):
        self.s = socket.create_connection(('127.0.0.1', port))
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b''
        self.seq = int(time.time()) & 0xFF
        self.noise, self.count = noise, 0
        self.again = 0
        self.small = 0          # (frames sent again lately: ask for smaller ones)

    def send(self, b):
        if self.noise:
            b = bytearray(b)
            for i in range(len(b)):
                self.count += 1
                if self.count % self.noise == 0:
                    b[i] ^= 0x04
            b = bytes(b)
        self.s.sendall(b)

    def read(self, timeout):
        self.s.settimeout(timeout)
        try:
            d = self.s.recv(65536)
        except socket.timeout:
            return False
        if not d:
            raise EOFError('the card closed the line')
        self.buf += d
        return True

    # the AT commands: a line, then the answer's lines up to OK or ERROR
    def at(self, cmd, timeout=2.0):
        self.buf = b''
        self.s.sendall(cmd.encode() + b'\r')
        lines, end = [], time.time() + timeout
        while time.time() < end:
            while b'\r\n' in self.buf:
                ln, self.buf = self.buf.split(b'\r\n', 1)
                ln = ln.decode('latin-1').strip()
                if ln.upper().startswith('AT'):
                    continue            # (the echo)
                if ln:
                    lines.append(ln)
                if ln in ('OK', 'ERROR'):
                    return lines
            self.read(max(0.01, end - time.time()))
        return lines

    # one exchange: the frame, its answer (sent again until one comes)
    def xchg(self, t, payload=b'', tries=20):
        self.seq = (self.seq + 1) & 0xFF
        f = frame(t, self.seq, payload)
        for _ in range(tries):
            self.buf = b''
            self.send(f)
            end = time.time() + 0.25
            while time.time() < end:
                i = self.buf.find(b'V')
                if i < 0:
                    self.buf = b''
                elif i > 0:
                    self.buf = self.buf[i:]
                if len(self.buf) >= 5:
                    n = struct.unpack('<H', self.buf[3:5])[0]
                    if n > 1024:
                        self.buf = self.buf[1:]
                        continue
                    if len(self.buf) >= 9 + n:
                        body, crc = self.buf[1:5 + n], struct.unpack('<I', self.buf[5 + n:9 + n])[0]
                        self.buf = self.buf[9 + n:]
                        if zlib.crc32(body) == crc and body[1] == self.seq:
                            return chr(body[0]), body[4:]
                        continue
                self.read(max(0.005, end - time.time()))
            self.again += 1
            self.small = 8
        raise TimeoutError('the card does not answer')


class Card:
    """the SD card: a folder; names are the card's bytes, kept as CMDR-DOS keeps them: each byte
    the UCS-2 character ISO-8859-15 gives it (so a Veranda name's ISO-8859-16
    bytes, Polish letters, look like "z\xb3y" in the folder, as on a real card)"""

    def __init__(self, root):
        self.root = root

    def host(self, path):
        p = path.decode('iso8859_15')
        assert p.startswith('/') and '..' not in p.split('/')
        return os.path.join(self.root, *[c for c in p.split('/') if c])

    def protected(self, path):
        return path.upper().startswith(b'/VERANDA/.SYSTEM/TASKS')

    def listing(self, path):
        d = self.host(path)
        if not os.path.isdir(d):
            return None
        recs = [(0, '"MODEL CARD"      FAT32')]
        for n in sorted(os.listdir(d)):
            st = os.stat(os.path.join(d, n))
            t = time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(st.st_mtime))
            if os.path.isdir(os.path.join(d, n)):
                recs.append((0, 'KB  "%s"   DIR  %s 10 00000000' % (n, t)))
            else:
                recs.append(((st.st_size + 1023) // 1024, 'KB  "%s"   PRG  %s 20 %08X' % (n, t, st.st_size)))
        recs.append((1234, 'MB FREE.'))
        return recs


def main():
    a = sys.argv[1:]
    port, root = int(a[0]), a[1]
    opt = {'--pin': '123456', '--rates': '460800,230400,115200', '--maxpay': '1024', '--noise': '0', '--seconds': '120'}
    i = 2
    while i < len(a):
        opt[a[i]] = a[i + 1]
        i += 2
    link, card = Link(port, int(opt['--noise'])), Card(root)
    maxpay = int(opt['--maxpay'])
    # the modem's rate and its firmware
    for _ in range(5):
        if 'OK' in link.at('AT', 0.5):
            break
    link.at('ATE0')
    ans = link.at('AT+VFILE?')
    if not ans or not ans[0].startswith('VFILE'):
        print('X16 NOFIRMWARE', flush=True)
        return
    top = int(ans[0].split()[2])
    up = None
    for rate in [int(r) for r in opt['--rates'].split(',') if int(r) <= top]:
        r = link.at('AT+VFILE=%d' % rate)
        if r[-1:] != ['OK']:
            print('X16 REFUSED %s' % ' '.join(r), flush=True)
            return
        t0 = time.time()
        try:
            t, p = link.xchg('H', bytes([1]) + struct.pack('<H', maxpay) + opt['--pin'].encode(), tries=8)
            if t == 'h':
                up = (rate, p)
                break
        except TimeoutError:
            pass
        while time.time() < t0 + 3.5:
            time.sleep(0.05)            # (the card goes back to the old rate after 3 s)
        print('X16 FALLBACK %d' % rate, flush=True)
        if 'OK' not in link.at('AT', 1.0):
            print('X16 LOST', flush=True)
            return
    if up is None:
        print('X16 NOLINK', flush=True)
        return
    rate, p = up
    maxpay = struct.unpack('<H', p[1:3])[0]
    print('X16 READY %d %s %d %d' % (rate, p[5:].decode(), struct.unpack('<H', p[3:5])[0], maxpay), flush=True)
    end = time.time() + float(opt['--seconds'])
    while time.time() < end and not os.path.exists(os.path.join(root, 'SHARE.END')):
        t, p = link.xchg('P')
        if t == 'n':
            if p:
                print('X16 EVENT %s' % p.decode('latin-1'), flush=True)
            time.sleep(0.01)
            continue
        if t == 'q':
            op(link, card, p, maxpay)
    link.xchg('B')
    print('X16 END again=%d' % link.again, flush=True)


def op(link, card, p, maxpay):
    oid, kind = p[0], chr(p[1])
    args = p[2:]

    def result(st, dos=0, extra=b'', msg=b''):
        link.xchg('R', bytes([oid, st, dos]) + extra + msg)

    if kind == 'g':
        off = struct.unpack('<I', args[:4])[0]
        path = args[4:].split(b'\0')[0]
    elif kind == 'p':
        size, crc, fl = struct.unpack('<IIB', args[:9])
        path = args[9:].split(b'\0')[0]
    else:
        parts = args.split(b'\0')
        path = parts[0]
    print('X16 OP %s %s' % (kind, path.decode('iso8859_15')), flush=True)
    h = card.host(path)
    if kind == 'l':
        recs = card.listing(path)
        if recs is None:
            return result(ENOTFOUND, 62)
        chunk = b''
        for blocks, text in recs:
            r = bytes([len(text.encode('iso8859_15'))]) + struct.pack('<H', blocks) + text.encode('iso8859_15')
            if 1 + len(chunk) + len(r) > maxpay:
                t, _ = link.xchg('D', bytes([oid]) + chunk)
                if t == 'x':
                    return result(EABORTED)
                chunk = b''
            chunk += r
        if chunk:
            link.xchg('D', bytes([oid]) + chunk)
        return result(OK)
    if kind == 'g':
        if os.path.isdir(h):
            return result(ISDIR)
        if not os.path.isfile(h):
            return result(ENOTFOUND, 62)
        size = os.path.getsize(h)
        t, _ = link.xchg('S', bytes([oid]) + struct.pack('<II', size, off))
        if t == 'x':
            return result(EABORTED)
        with open(h, 'rb') as f:
            f.seek(off)
            while True:
                b = f.read(255 if link.small else maxpay - 1)
                link.small = max(0, link.small - 1)
                if not b:
                    break
                t, _ = link.xchg('D', bytes([oid]) + b)
                if t == 'x':
                    return result(EABORTED)
        return result(OK)
    if kind == 'p':
        if card.protected(path):
            return result(EPROTECTED)
        if os.path.isdir(h):
            return result(ISDIR)
        if os.path.exists(h) and not fl & 1:
            return result(EEXISTS, 63)
        if not os.path.isdir(os.path.dirname(h)):
            return result(ENOTFOUND, 62)
        tmp = os.path.join(os.path.dirname(h), TEMP)
        mine, got = 0, 0
        with open(tmp, 'wb') as f:
            while True:
                want = 256 if link.small else maxpay
                link.small = max(0, link.small - 1)
                t, d = link.xchg('G', bytes([oid]) + struct.pack('<H', want - 2))
                if t == 'x':
                    f.close()
                    os.remove(tmp)
                    return result(EABORTED)
                if d[1:2] == b'W':
                    time.sleep(0.005)
                    continue
                if d[1:2] == b'E':
                    theirs, total = struct.unpack('<II', d[2:10])
                    break
                f.write(d[2:])
                mine = zlib.crc32(d[2:], mine)
                got += len(d) - 2
        if got != size or total != got or theirs != mine or (fl & 2 and crc != mine):
            os.remove(tmp)
            return result(ECRC, 0, struct.pack('<II', got, mine))
        os.replace(tmp, h)
        return result(OK, 0, struct.pack('<II', got, mine))
    if kind == 's':
        if not os.path.isfile(h):
            return result(ISDIR if os.path.isdir(h) else ENOTFOUND, 62)
        c, n = 0, 0
        with open(h, 'rb') as f:
            while True:
                b = f.read(4096)
                if not b:
                    break
                c, n = zlib.crc32(b, c), n + len(b)
                link.xchg('W', bytes([oid]))
        return result(OK, 0, struct.pack('<II', n, c))
    if kind == 'm':
        if os.path.exists(h):
            return result(EEXISTS, 63)
        if not os.path.isdir(os.path.dirname(h)):
            return result(ENOTFOUND, 62)
        os.mkdir(h)
        return result(OK)
    if kind == 'r':
        if card.protected(path):
            return result(EPROTECTED)
        if os.path.isdir(h):
            if os.listdir(h):
                return result(ENOTEMPTY)
            os.rmdir(h)
            return result(OK)
        if not os.path.exists(h):
            return result(ENOTFOUND, 62)
        os.remove(h)
        return result(OK)
    if kind == 'n':
        to = parts[1].decode('iso8859_15')
        if card.protected(path):
            return result(EPROTECTED)
        if not os.path.exists(h):
            return result(ENOTFOUND, 62)
        dst = os.path.join(os.path.dirname(h), to)
        if os.path.exists(dst):
            return result(EEXISTS, 63)
        os.rename(h, dst)
        return result(OK)
    return result(EBADPATH)


if __name__ == '__main__':
    main()
