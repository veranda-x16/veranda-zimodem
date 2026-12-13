#!/usr/bin/env python3
"""The resampler's prototype filter for zimodem/src/vmp3 (AT+VMP3): one side
of a Kaiser-windowed sinc (beta 8), 8 zero crossings, 64 points each, in
Q15, written as zimodem/src/vmp3/vm_proto.c. The firmware scales it to each
rate's cutoff in integers (vmp3.c, vm_rs_new); host/vmp3model.py reads the
table back from the C file, so the three agree to the bit.

    python3 tools/gen_vmp3_proto.py > zimodem/src/vmp3/vm_proto.c

MIT licence (see LICENSE.vpic)."""
import math

Z, L, BETA = 8, 64, 8.0


def i0(x):
    s, t, k = 1.0, 1.0, 1
    while t > 1e-12 * s:
        t *= (x / (2 * k)) ** 2
        s += t
        k += 1
    return s


def h(i):
    x = i / L
    sinc = 1.0 if i == 0 else math.sin(math.pi * x) / (math.pi * x)
    w = i0(BETA * math.sqrt(max(0.0, 1 - (x / Z) ** 2))) / i0(BETA)
    return sinc * w


v = [int(round(h(i) * 32767)) for i in range(Z * L + 1)]
v[-1] = 0
print('/* the resampler\'s prototype filter (tools/gen_vmp3_proto.py: Kaiser-windowed')
print('   sinc, beta %g, %d zero crossings, %d points each, Q15). MIT licence (LICENSE.vpic). */' % (BETA, Z, L))
print('#include <stdint.h>')
print('const int16_t vm_proto[%d] = {' % len(v))
for k in range(0, len(v), 12):
    print('    ' + ', '.join('%d' % x for x in v[k:k + 12]) + ',')
print('};')
