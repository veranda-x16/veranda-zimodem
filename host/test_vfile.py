#!/usr/bin/env python3
"""VFILE on a PC: host/vfile (the firmware's core, zimodem/src/vfile, with
sockets) and host/vfilex16.py (the X16's side, a folder for its card).

    python3 test_vfile.py ./vfile

1. vfile unit: CRC-32, frames, names (ISO-8859-16, Veranda's set; the refused ones),
   the long listing's lines, the session (hello, a frame sent again, a
   damaged frame, resynchronising, the X16 silent)
2. the stand-in with the X16's side: the web page and the API by HTTP:
   the PIN (wrong ones, the lock), ls, put (with its CRC, a wrong CRC: no
   file left), get (and from an offset), sum, mkdir, mv, rm (a folder not
   empty refused), bad paths, a protected folder, two requests at once,
   a client gone half way through an upload
3. noise on the X16's frames: every one sent again until it comes whole
4. a link that does not work above 230400: the X16 falls back
5. stock Zimodem (no AT+VFILE) and a card without Wi-Fi

What only the card can show (the ESP32's UART at the rates, its Wi-Fi, the
X16's own program) is not shown here (FILES.md). Copyright (c) 2026 Marcin
Spoczynski. MIT licence (LICENSE.vpic).
"""
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zlib

prog = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else './vfile')
here = os.path.dirname(os.path.abspath(__file__))
bad = 0


def check(name, cond, detail=''):
    global bad
    print('%s %s%s' % ('ok  ' if cond else 'FAIL', name, (': ' + str(detail)) if detail and not cond else ''), flush=True)
    if not cond:
        bad += 1


class Rig:
    def __init__(self, tmp, card_args=(), x16_args=()):
        self.card = os.path.join(tmp, 'card')
        os.makedirs(self.card, exist_ok=True)
        pf = os.path.join(tmp, 'ports')
        if os.path.exists(pf):
            os.remove(pf)
        self.log = os.path.join(tmp, 'card.log')
        self.cp = subprocess.Popen([prog, 'card', '--portfile', pf, '--log', self.log, '--once'] + list(card_args))
        for _ in range(100):
            if os.path.exists(pf):
                break
            time.sleep(0.05)
        self.sport, self.hport = map(int, open(pf).read().split())
        self.x = subprocess.Popen([sys.executable, '-I', '-B', os.path.join(here, 'vfilex16.py'), str(self.sport), self.card]
                                  + list(x16_args), stdout=subprocess.PIPE, text=True)
        self.out = []
        self.ready = None
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for ln in self.x.stdout:
            self.out.append(ln.strip())
            if ln.startswith('X16 READY') or ln.startswith('X16 NO') or ln.startswith('X16 REFUSED'):
                self.ready = ln.strip()

    def wait(self, t=20):
        end = time.time() + t
        while self.ready is None and time.time() < end:
            time.sleep(0.05)
        return self.ready or ''

    def req(self, method, path, body=None, pin='123456', headers=None, timeout=30):
        c = http.client.HTTPConnection('127.0.0.1', self.hport, timeout=timeout)
        h = dict(headers or {})
        if pin is not None:
            h['X-PIN'] = pin
        c.request(method, path, body=body, headers=h)
        r = c.getresponse()
        data = r.read()
        c.close()
        return r.status, data, r

    def j(self, method, path, body=None, **kw):
        st, data, _ = self.req(method, path, body, **kw)
        try:
            return st, json.loads(data.decode())
        except ValueError:
            return st, {'raw': data[:200]}

    def end(self):
        open(os.path.join(self.card, 'SHARE.END'), 'w').close()     # (the X16's side says goodbye)
        try:
            self.x.wait(15)
        except subprocess.TimeoutExpired:
            self.x.kill()
        try:
            self.cp.wait(15)
        except subprocess.TimeoutExpired:
            self.cp.kill()


def q(p):
    return urllib.parse.quote(p, safe='/')


def main():
    rc = subprocess.run([prog, 'unit'], capture_output=True, text=True)
    check('vfile unit', rc.returncode == 0 and 'unit: ok' in rc.stdout, rc.stdout[-2000:])
    tmp = tempfile.mkdtemp(prefix='vfile-')
    try:
        session(tmp)
        noise(os.path.join(tmp, 'n'))
        fallback(os.path.join(tmp, 'f'))
        refused(os.path.join(tmp, 'r'))
    finally:
        if bad == 0:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print('(left in %s)' % tmp)
    print('test_vfile: %s' % ('ok' if bad == 0 else '%d FAILED' % bad))
    return 1 if bad else 0


def session(tmp):
    r = Rig(tmp)
    rd = r.wait()
    check('the X16 ready at 460800', rd.startswith('X16 READY 460800 127.0.0.1'), rd)
    os.makedirs(os.path.join(r.card, 'DOCUMENTS'))
    os.makedirs(os.path.join(r.card, 'VERANDA', '.SYSTEM', 'TASKS'))
    open(os.path.join(r.card, 'DOCUMENTS', 'Letter.txt'), 'wb').write(b'Dear X16,\n' * 50)
    st, data, resp = r.req('GET', '/', pin=None)
    check('the page', st == 200 and b'Veranda File Share' in data and resp.getheader('Content-Type').startswith('text/html'))
    st, j = r.j('GET', '/api/info', pin=None)
    check('no PIN: 401', st == 401 and not j['ok'])
    st, j = r.j('GET', '/api/info')
    check('info', st == 200 and j['ok'] and j['baud'] == 460800 and j['maxpay'] == 1024, j)
    st, j = r.j('GET', '/api/info?pin=123456', pin=None)
    check('the PIN in the query', st == 200 and j['ok'])
    st, j = r.j('GET', '/api/ls?path=/')
    names = {e['name']: e for e in j.get('entries', [])}
    check('ls /', st == 200 and j['ok'] and names.get('DOCUMENTS', {}).get('dir') and j['volume'] == 'MODEL CARD'
          and j['free'] == '1234 MB FREE.', j)
    st, j = r.j('GET', '/api/ls?path=/DOCUMENTS')
    e = j['entries'][0] if j.get('entries') else {}
    check('ls a folder: the exact size', e.get('name') == 'Letter.txt' and e.get('size') == 500 and e.get('exact'), j)
    st, j = r.j('GET', '/api/ls?path=/NOPE')
    check('ls a folder not there: 404', st == 404 and not j['ok'], j)
    # put
    data = os.urandom(70000)
    crc = '%08x' % zlib.crc32(data)
    t0 = time.time()
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/Random%20data.bin&crc=' + crc, data)
    dt = time.time() - t0
    on = open(os.path.join(r.card, 'DOCUMENTS', 'Random data.bin'), 'rb').read() if st == 200 else b''
    check('put 70,000 bytes with their CRC', st == 200 and j['ok'] and j['crc'] == crc and on == data, j)
    print('      (%.0f KB/s through the stand-in, which has no rate)' % (70000 / 1024 / max(dt, 0.001)))
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/Bad.bin&crc=00000000', b'x' * 5000)
    check('put with a wrong CRC: refused, no file, no temporary', st == 422 and not os.path.exists(os.path.join(r.card, 'DOCUMENTS', 'Bad.bin'))
          and not os.path.exists(os.path.join(r.card, 'DOCUMENTS', '~SHARE.TMP')), (st, j))
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/Empty.txt', b'')
    check('put an empty file', st == 200 and os.path.getsize(os.path.join(r.card, 'DOCUMENTS', 'Empty.txt')) == 0, j)
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/Letter.txt&replace=0', b'new')
    check('put over a file with replace=0: 409', st == 409, j)
    st, j = r.j('POST', '/api/put?path=/DOCUMENTS/caf%C3%A9%20%E2%82%AC.txt', 'é€'.encode())
    check('a name in ISO-8859-16 on the card', st == 200 and os.path.exists(os.path.join(r.card, 'DOCUMENTS', 'café €.txt')), j)
    st, j = r.j('GET', '/api/ls?path=/DOCUMENTS')
    check('and back as UTF-8 in the listing', 'café €.txt' in [e['name'] for e in j['entries']], j)
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/%C5%81%C3%B3d%C5%BA%20%C5%BC%C3%B3%C5%82w.txt', b'x')
    check('a Polish name (Łódź żółw.txt) on the card in Veranda\'s bytes (as CMDR-DOS keeps them)', st == 200
          and os.path.exists(os.path.join(r.card, 'DOCUMENTS', 'Łódź żółw.txt'.encode('iso8859_16').decode('iso8859_15'))), j)
    st, j = r.j('GET', '/api/ls?path=/DOCUMENTS')
    check('and back as UTF-8 in the listing', 'Łódź żółw.txt' in [e['name'] for e in j['entries']], j)
    st, j = r.j('PUT', '/api/put?path=/DOCUMENTS/%C5%99.txt', b'x')
    check('a name outside ISO-8859-16 (ř): 400', st == 400, j)
    for p in ('/A:B', '/A/../B', '/DOCUMENTS/x*y', 'relative', '/$DIR', '/a,p'):
        st, j = r.j('PUT', '/api/put?path=' + q(p), b'x')
        check('bad path %r: 400' % p, st == 400 and not j['ok'], (st, j))
    st, j = r.j('PUT', '/api/put?path=/VERANDA/.SYSTEM/TASKS/T1.SWP', b'x')
    check('a set-aside program\'s file: 403', st == 403, j)
    st, j = r.j('GET', '/api/ls?path=/', headers={'Expect': '100-continue'})
    # get
    st, got, resp = r.req('GET', '/api/get?path=/DOCUMENTS/Random%20data.bin')
    check('get', st == 200 and got == data and resp.getheader('Content-Length') == '70000'
          and 'Random' in resp.getheader('Content-Disposition'), (st, len(got)))
    st, got, resp = r.req('GET', '/api/get?path=/DOCUMENTS/Random%20data.bin&offset=65536')
    check('get from an offset', st == 200 and got == data[65536:], (st, len(got)))
    st, got, resp = r.req('GET', '/api/get?path=/DOCUMENTS/Empty.txt')
    check('get an empty file', st == 200 and got == b'', (st, got))
    st, j = r.j('GET', '/api/get?path=/DOCUMENTS')
    check('get a folder: 400', st == 400, j)
    st, j = r.j('GET', '/api/sum?path=/DOCUMENTS/Random%20data.bin')
    check('sum', st == 200 and j['size'] == 70000 and j['crc'] == crc, j)
    # folders, renames, deletes
    st, j = r.j('POST', '/api/mkdir?path=/DOCUMENTS/New%20folder')
    check('mkdir', st == 200 and os.path.isdir(os.path.join(r.card, 'DOCUMENTS', 'New folder')), j)
    st, j = r.j('POST', '/api/mkdir?path=/DOCUMENTS/New%20folder')
    check('mkdir again: 409', st == 409, j)
    st, j = r.j('POST', '/api/mv?path=/DOCUMENTS/Letter.txt&to=Letter%202.txt')
    check('mv', st == 200 and os.path.exists(os.path.join(r.card, 'DOCUMENTS', 'Letter 2.txt')), j)
    st, j = r.j('POST', '/api/mv?path=/DOCUMENTS/Letter%202.txt&to=../x')
    check('mv to a path: 400', st == 400, j)
    st, j = r.j('POST', '/api/rm?path=/DOCUMENTS')
    check('rm a folder not empty: 409', st == 409, j)
    st, j = r.j('POST', '/api/rm?path=/DOCUMENTS/Letter%202.txt')
    check('rm', st == 200 and not os.path.exists(os.path.join(r.card, 'DOCUMENTS', 'Letter 2.txt')), j)
    st, j = r.j('GET', '/api/rm?path=/DOCUMENTS/Empty.txt')
    check('rm by GET: 405', st == 405, j)
    # two at once: both answered, one after the other
    res = []
    th = [threading.Thread(target=lambda: res.append(r.j('GET', '/api/sum?path=/DOCUMENTS/Random%20data.bin')[0]))
          for _ in range(3)]
    [t.start() for t in th]
    [t.join(60) for t in th]
    check('three requests at once: all answered', res == [200, 200, 200], res)
    # an upload whose client goes away half way
    import socket
    s = socket.create_connection(('127.0.0.1', r.hport))
    s.sendall(b'PUT /api/put?path=/DOCUMENTS/Half.bin HTTP/1.1\r\nHost: x\r\nX-PIN: 123456\r\nContent-Length: 100000\r\n\r\n'
              + b'h' * 30000)
    time.sleep(1.0)
    s.close()
    time.sleep(1.0)
    st, j = r.j('GET', '/api/ls?path=/DOCUMENTS')
    names = [e['name'] for e in j['entries']]
    check('an upload cut short: no file, no temporary left', st == 200 and 'Half.bin' not in names
          and not os.path.exists(os.path.join(r.card, 'DOCUMENTS', '~SHARE.TMP')), names)
    # wrong PINs: the lock, and the X16 told
    codes = [r.j('GET', '/api/info', pin='000000')[0] for _ in range(6)]
    check('five wrong PINs, then locked (429)', codes[:5] == [401] * 5 and codes[5] == 429, codes)
    st, j = r.j('GET', '/api/info')
    check('the right PIN locked out too, for a while', st == 429, j)
    time.sleep(0.5)
    check('the X16 told of the wrong PINs', any(o.startswith('X16 EVENT Wrong PIN from 127.0.0.1') for o in r.out), r.out[-5:])
    r.end()
    check('goodbye: the X16 ends, the card goes back to command mode', any(o.startswith('X16 END') for o in r.out)
          and 'goodbye' in open(r.log).read(), r.out[-3:])


def noise(tmp):
    r = Rig(tmp, card_args=('--noise', '4999'), x16_args=('--noise', '5003'))
    rd = r.wait()
    check('noise: ready', rd.startswith('X16 READY'), rd)
    data = os.urandom(40000)
    st, j = r.j('PUT', '/api/put?path=/N.bin&crc=%08x' % zlib.crc32(data), data, timeout=120)
    st2, got, _ = r.req('GET', '/api/get?path=/N.bin', timeout=120)
    r.end()
    log = open(r.log).read()
    again = [o for o in r.out if o.startswith('X16 END')]
    check('noise both ways: put and get whole (frames sent again)', st == 200 and st2 == 200 and got == data
          and again and int(again[0].split('again=')[1]) > 0, (st, st2, again))
    check('the damaged frames counted by the card', 'bad 0,' not in log, log[-300:])


def fallback(tmp):
    r = Rig(tmp, card_args=('--failabove', '230400'))
    rd = r.wait(40)
    check('a link that fails above 230400: falls back to 230400', rd.startswith('X16 READY 230400')
          and 'X16 FALLBACK 460800' in r.out, (rd, r.out))
    st, j = r.j('GET', '/api/ls?path=/')
    check('and works there', st == 200 and j['ok'], j)
    r.end()


def refused(tmp):
    r = Rig(os.path.join(tmp, 'a'), card_args=('--nofirmware',))
    check('stock Zimodem: no firmware', r.wait() == 'X16 NOFIRMWARE')
    r.x.wait(10)
    r.cp.kill()
    r = Rig(os.path.join(tmp, 'b'), card_args=('--nowifi',))
    check('no Wi-Fi: AT+VFILE= refused', r.wait().startswith('X16 REFUSED'))
    r.x.wait(10)
    r.cp.kill()


if __name__ == '__main__':
    sys.exit(main())
