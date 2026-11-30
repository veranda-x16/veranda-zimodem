#!/usr/bin/env python3
"""The partition table of an ESP32 flash image (a backup made with
esptool.py read_flash, or a merged image), and how to flash Veranda Zimodem
over it (FLASHING.md).

    tools/parttable.py backup.bin [app.bin]

The app needs an app0 slot at 0x10000 at least as large as itself: then
only the app (0x10000) and boot_app0.bin (0xe000: boot app0) are written,
and the card keeps its bootloader, its partition table and its settings
(NVS, SPIFFS). Else the merged image (0x0), and the Wi-Fi set up again.

MIT licence (see LICENSE.vpic)."""
import os
import struct
import sys


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    d = open(sys.argv[1], 'rb').read()
    app = len(open(sys.argv[2], 'rb').read()) if len(sys.argv) > 2 else None
    if len(d) < 0x9000:
        sys.exit('%s: too short for a flash image (%d bytes)' % (sys.argv[1], len(d)))
    if d[0x1000] == 0xE9:
        print('the bootloader at 0x1000; the flash size its header says: %s' % {
            0: '1 MB', 1: '2 MB', 2: '4 MB', 3: '8 MB', 4: '16 MB'}.get(d[0x1003] >> 4, '?'))
    t = d[0x8000:0x9000]
    rows = []
    for i in range(0, len(t), 32):
        e = t[i:i + 32]
        if e[:2] != b'\xaa\x50':
            break
        ty, st, off, size = struct.unpack('<BBII', e[2:12])
        name = e[12:28].rstrip(b'\0').decode('latin-1')
        rows.append((name, ty, st, off, size))
        print('%-10s type %d subtype %3d at 0x%06x, %7d bytes' % (name, ty, st, off, size))
    if not rows:
        sys.exit('no partition table at 0x8000: flash the merged image (FLASHING.md)')
    app0 = [r for r in rows if r[1] == 0 and r[3] == 0x10000]
    ota = [r for r in rows if r[1] == 1 and r[2] == 0]
    if app0 and ota and (app is None or app0[0][4] >= app):
        print('app0 at 0x10000 of %d bytes%s: write the app at 0x10000 and boot_app0.bin at 0x%x; '
              'the card keeps its settings' % (app0[0][4], ' (the app: %d)' % app if app else '', ota[0][3]))
    else:
        print('no app slot at 0x10000 large enough%s: write the merged image at 0x0, then set the Wi-Fi up again '
              '(AT+CONFIG)' % (' (the app: %d bytes)' % app if app else ''))


if __name__ == '__main__':
    main()
