#!/usr/bin/env python3
"""The firmware's TLS (zimodem/src/vtls) on a PC: host/vtls_test.

    python3 test_vtls.py ./vtls_test            the pieces without a network, the roots
    VTLS_NET=1 python3 test_vtls.py ./vtls_test  and real servers: good ones, badssl.com's
                                                 bad certificates, a clock moved, STARTTLS
                                                 on SMTP and IMAP

These run the same C as the card, on the PC's mbedtls 3 held to TLS 1.2;
the card's mbedtls is 2.28, its transport Zimodem's WiFiClient: what only
the card can show is not shown here (TLS.md).

Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
"""
import os
import re
import subprocess
import sys

prog = sys.argv[1] if len(sys.argv) > 1 else './vtls_test'
bad = 0


def run(*args, timeout=90):
    p = subprocess.run([prog] + [str(a) for a in args], capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout


def check(name, cond, detail=''):
    global bad
    print('%s %s%s' % ('ok  ' if cond else 'FAIL', name, (': ' + detail) if detail and not cond else ''))
    if not cond:
        bad += 1


rc, out = run('unit')
check('unit', rc == 0 and 'unit: ok' in out, out)
rc, out = run('roots')
check('roots', rc == 0 and 'roots:' in out and ': ok' in out, out)

if os.environ.get('VTLS_NET') == '1':
    Y2040, Y2025 = 2208988800, 1735776000
    cases = [
        # (what, args, the result expected, data expected)
        ('api.anthropic.com (a cross-signed GTS root)', ('connect', 'api.anthropic.com', 443, 1), 0, True),
        ('api.openai.com', ('connect', 'api.openai.com', 443, 1), 0, True),
        ('generativelanguage.googleapis.com', ('connect', 'generativelanguage.googleapis.com', 443, 1), 0, True),
        ('badssl.com', ('connect', 'badssl.com', 443, 1), 0, True),
        ('expired.badssl.com', ('connect', 'expired.badssl.com', 443, 1), 5, False),
        ('wrong.host.badssl.com', ('connect', 'wrong.host.badssl.com', 443, 1), 4, False),
        ('self-signed.badssl.com', ('connect', 'self-signed.badssl.com', 443, 1), 3, False),
        ('untrusted-root.badssl.com', ('connect', 'untrusted-root.badssl.com', 443, 1), 3, False),
        ('self-signed.badssl.com, checking off', ('connect', 'self-signed.badssl.com', 443, 0), 0, True),
        ('wrong.host.badssl.com, checking off', ('connect', 'wrong.host.badssl.com', 443, 0), 0, True),
        ('the clock in 2040 (vtls.c\'s own date check)', ('connect', 'badssl.com', 443, 1, Y2040), 5, False),
        ('the clock in Jan 2025 (vtls.c\'s own date check)', ('connect', 'api.anthropic.com', 443, 1, Y2025), 6, False),
        ('the clock unknown: dates not checked', ('connect', 'badssl.com', 443, 1, 0), 0, True),
        ('TLS 1.0 only: refused', ('connect', 'tls-v1-0.badssl.com', 1010, 1), 2, False),
        ('STARTTLS smtp.gmail.com:587', ('smtp', 'smtp.gmail.com', 587, 1), 0, True),
        ('STARTTLS smtp.office365.com:587', ('smtp', 'smtp.office365.com', 587, 1), 0, True),
        ('STARTTLS outlook.office365.com:143 (IMAP)', ('imap', 'outlook.office365.com', 143, 1), 0, True),
    ]
    for what, args, want, data in cases:
        try:
            rc, out = run(*args)
        except subprocess.TimeoutExpired:
            check(what, False, 'timed out')
            continue
        m = re.search(r'^RESULT (\d+)', out, re.M)
        got = int(m.group(1)) if m else -1
        dated = re.search(r'dates=1', out) is not None
        ok = got == want and (not data or 'DATA ok' in out)
        if what == 'the clock unknown: dates not checked':
            ok = ok and not dated
        elif want == 0 and args[3] == 1 and len(args) == 4:
            ok = ok and dated
        line = m.group(0) if m else out.strip()[-200:]
        check(what, ok, 'expected %d%s, got: %s' % (want, ' and data' if data else '', line))
else:
    print('(VTLS_NET=1 for the real servers)')

print('test_vtls: %s' % ('FAIL (%d)' % bad if bad else 'ok'))
sys.exit(1 if bad else 0)
