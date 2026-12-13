#!/usr/bin/env python3
"""VFILE: zimodem/src/vfile/page.html (the page the card serves) as the C
string zimodem/src/vfile/vf_page.h. Run after changing the page:

    python3 host/vfpage.py

Copyright (c) 2026 Marcin Spoczynski. MIT licence (LICENSE.vpic).
"""
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
src = os.path.join(here, '..', 'zimodem', 'src', 'vfile', 'page.html')
dst = os.path.join(here, '..', 'zimodem', 'src', 'vfile', 'vf_page.h')
data = open(src, 'rb').read()
lines = ['/* the page (page.html), made by host/vfpage.py: do not edit */',
         '#ifndef VF_PAGE_H', '#define VF_PAGE_H', 'static const char vf_page[] =']
for ln in data.split(b'\n'):
    if not ln:
        continue
    s = ''.join(chr(c) if 32 <= c < 127 and c not in (34, 92) else '\\%03o' % c for c in ln + b'\n')
    s = s.replace('??', '?\\077')
    lines.append('  "%s"' % s)
lines += ['  ;', '#endif', '']
open(dst, 'w').write('\n'.join(lines))
print('vf_page.h: %d bytes' % len(data), file=sys.stderr)
