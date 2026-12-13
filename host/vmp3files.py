#!/usr/bin/env python3
"""Music made for AT+VMP3's tests (host/test_vmp3.py, Veranda's gate radio):
original, generated here, no recording of anyone's.

    vmp3files.py DIR [SECONDS]

writes DIR/tune.wav (44.1 kHz stereo, 16-bit: a little piece in A minor:
pads, a bass, a melody with vibrato, a kick, a hi-hat, a sweep at the
end), DIR/tune-mono.raw (its mono mix as vmp3.c makes it, 16-bit), and with
lame (or ffmpeg) on the PATH the stations' MP3s:
    tune128.mp3   MPEG-1 layer III, 128 kbps CBR, 44.1 kHz stereo
    tune64m.mp3   MPEG-2, 64 kbps, 22.05 kHz mono
    tune192.mp3   MPEG-1, 192 kbps, 48 kHz joint stereo
Prints the MP3s made ("none": no encoder).

MIT licence (see LICENSE.vpic)."""
import math
import os
import random
import shutil
import struct
import subprocess
import sys

SR = 44100


def note(n):
    return 440.0 * 2 ** ((n - 69) / 12)


def tune(secs):
    rnd = random.Random(1957)
    n = int(SR * secs)
    L = [0.0] * n
    R = [0.0] * n
    beat = 60 / 112                          # 112 bpm
    chords = [(57, 60, 64), (53, 57, 60), (48, 52, 55), (55, 59, 62)]   # Am F C G
    bass = [45, 41, 36, 43]
    mel = [76, 74, 72, 74, 76, 76, 76, 0, 74, 74, 74, 0, 76, 79, 79, 0,
           76, 74, 72, 74, 76, 76, 76, 76, 74, 74, 76, 74, 72, 0, 0, 0]
    sweep0 = secs - 2.5
    for i in range(n):
        t = i / SR
        b = t / beat
        bar = int(b // 4) % 4
        if t < sweep0:
            # pads: three detuned saws (a few harmonics), slow swell each bar
            env = 0.5 + 0.5 * math.sin(math.pi * ((b % 4) / 4))
            s = 0.0
            for k, m in enumerate(chords[bar]):
                f = note(m)
                for h in (1, 2, 3, 4):
                    s += math.sin(2 * math.pi * f * h * t * (1 + 0.0007 * k)) / (h * 1.6)
            pad = 0.045 * env * s
            # bass on the beat, decaying
            bt = (b % 1) * beat
            bf = note(bass[bar])
            bs = 0.22 * math.exp(-bt * 3) * (math.sin(2 * math.pi * bf * t) + 0.3 * math.sin(4 * math.pi * bf * t))
            # melody, an eighth note a step
            st = int(b * 2) % len(mel)
            m = mel[st]
            mt = (b * 2 % 1) * beat / 2
            ms = 0.0
            if m:
                f = note(m) * (1 + 0.004 * math.sin(2 * math.pi * 5.5 * t))
                me = min(1.0, mt * 80) * math.exp(-mt * 4)
                ms = 0.16 * me * (math.sin(2 * math.pi * f * t) + 0.25 * math.sin(6 * math.pi * f * t))
            # kick on 1 and 3, hi-hat on the eighths
            kt = (b % 2) * beat
            kick = 0.5 * math.exp(-kt * 18) * math.sin(2 * math.pi * (50 + 90 * math.exp(-kt * 30)) * kt)
            ht = (b * 2 % 1) * beat / 2
            hat = 0.05 * math.exp(-ht * 60) * (rnd.random() * 2 - 1)
            L[i] = pad * 1.1 + bs + ms * 0.8 + kick + hat * 0.7
            R[i] = pad * 0.9 + bs + ms * 1.1 + kick + hat * 1.2
        else:
            # a sweep, 100 Hz to 18 kHz (what the filters let through)
            u = (t - sweep0) / 2.5
            f0, f1 = 100.0, 18000.0
            ph = 2 * math.pi * f0 * 2.5 * ((f1 / f0) ** u - 1) / math.log(f1 / f0)
            L[i] = R[i] = 0.35 * math.sin(ph) * min(1.0, (2.5 - (t - sweep0)) * 8)
    return L, R


def main():
    d = sys.argv[1]
    secs = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
    os.makedirs(d, exist_ok=True)
    L, R = tune(secs)
    li = [max(-32768, min(32767, int(round(x * 32767)))) for x in L]
    ri = [max(-32768, min(32767, int(round(x * 32767)))) for x in R]
    with open(os.path.join(d, 'tune.wav'), 'wb') as f:
        data = b''.join(struct.pack('<hh', a, b) for a, b in zip(li, ri))
        f.write(b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVEfmt ' +
                struct.pack('<IHHIIHH', 16, 1, 2, SR, SR * 4, 4, 16) + b'data' + struct.pack('<I', len(data)) + data)
    with open(os.path.join(d, 'tune-mono.raw'), 'wb') as f:
        f.write(b''.join(struct.pack('<h', (a + b) >> 1) for a, b in zip(li, ri)))
    wav = os.path.join(d, 'tune.wav')
    made = []
    jobs = [('tune128.mp3', ['-b', '128', '--cbr', '-m', 's'], ['-b:a', '128k']),
            ('tune64m.mp3', ['-b', '64', '--resample', '22.05', '-m', 'm'], ['-b:a', '64k', '-ar', '22050', '-ac', '1']),
            ('tune192.mp3', ['-b', '192', '--resample', '48', '-m', 'j'], ['-b:a', '192k', '-ar', '48000'])]
    for name, lame, ff in jobs:
        out = os.path.join(d, name)
        if shutil.which('lame'):
            r = subprocess.run(['lame', '--quiet', '--noreplaygain', '-t'] + lame + [wav, out])
        elif shutil.which('ffmpeg'):
            r = subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', wav, '-c:a', 'libmp3lame'] + ff + [out])
        else:
            break
        if r.returncode == 0:
            made.append(name)
    print(' '.join(made) if made else 'none')


if __name__ == '__main__':
    main()
