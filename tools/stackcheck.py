#!/usr/bin/env python3
"""The stack the ESP32 build needs, from its machine code (build.sh runs it).

    stackcheck.py <objdump> <elf>

For each root: the deepest chain of direct calls, each function's frame
(its "entry a1, N"), against the task's stack less a margin for what is not
seen here (calls through pointers: the io tables, lwIP, newlib's printf;
interrupts). The PC tests cannot see this: a PC's stack is 8 MB.
"""
import re, subprocess, sys
MARGIN = 2048
ROOTS = [  # symbol (demangled, its start), the task's stack
    ('ZVfileMode::serialIncoming(', 12288),
    ('ZVfileMode::loop(', 12288),
    ('Vmp3Client::write(unsigned char const*', 12288),
    ('ZVmp3Mode::serialIncoming(', 12288),
    ('ZVmp3Mode::loop(', 12288),
    # (called through vl_io from serialIncoming's chain: that one's 1 KB off)
    ('vlStart(', 12288 - 1024),
    ('vmp3Task(', 26624),
]
text = subprocess.run([sys.argv[1], '-d', '-C', sys.argv[2]], capture_output=True, text=True, errors='replace').stdout
name, frame, calls, cur = {}, {}, {}, None
for l in text.splitlines():
    m = re.match(r'([0-9a-f]+) <(.+)>:$', l)
    if m:
        cur = int(m[1], 16); name[cur] = m[2]; calls[cur] = set(); continue
    if cur is None: continue
    m = re.search(r'\tentry\ta1, (\w+)', l)
    if m: frame[cur] = int(m[1], 0); continue
    m = re.search(r'\t(?:call\d+|j)\t([0-9a-f]+) <', l)
    if m: calls[cur].add(int(m[1], 16))
sys.setrecursionlimit(10000)
# panics end the program: not a depth that matters
STOP = re.compile(r'abort|panic|__assert|_esp_error_check|__stack_chk_fail|__cxa|terminate|_Unwind')
def deep(f, path, memo):
    if f in path or f not in frame or STOP.search(name[f]): return 0, ()
    if f in memo: return memo[f]
    best = (0, ())
    for c in calls[f]:
        d = deep(c, path | {f}, memo)
        if d[0] > best[0]: best = d
    memo[f] = (frame[f] + best[0], (f,) + best[1])
    return memo[f]
bad = 0
for root, stack in ROOTS:
    fs = [f for f in name if name[f].startswith(root)]
    if not fs:
        print('stackcheck: %s not found' % root); bad = 1; continue
    n, chain = deep(fs[0], frozenset(), {})
    ok = n + MARGIN <= stack
    bad |= not ok
    print('stackcheck: %-4s %-42s %6d of %d: %s' % ('ok' if ok else 'FAIL', root, n, stack,
          ' > '.join('%s %d' % (name[f].split('(')[0][-24:], frame[f]) for f in chain if frame[f] >= 200)))
sys.exit(bad)
