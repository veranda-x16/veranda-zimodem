# Veranda Zimodem

[Zimodem](https://github.com/bozimmerman/Zimodem) for the Commander X16's
Wi-Fi card (TexElec's "Serial & ESP32 Network Card"), with two commands added
for [Veranda](https://github.com/veranda-x16): `AT+VPIC`, which has the card's
ESP32 fetch a picture, decode it, make it the size the X16 shows, give it at
most 15 colours and send the X16 its tiles, ready for VERA. Veranda Web uses
it when it is there, and decodes pictures on the X16 itself when it is not.
Version 1.1 also makes a picture in up to 15 palettes of 15 colours (each
8 x 8 tile its own; Veranda Web asks for 9: 135 colours) and the full view
for the X16's 320 x 240 canvas in 236 colours; every 1.0 request is
answered byte for byte as before.

VCHIP 1.0 adds `AT+VCHIP`, which has the ESP32 fetch a chip-music file (a
VGM or VGZ with a YM2151 and/or an SN76489, a ZSM, or one track of a ZIP of
them, by HTTP ranges) and send the X16 its music as register writes for its
own YM2151 and VERA PSG, in time with its frames: the YM2151's pitch
corrected for the X16's 3.579545 MHz chip, the SN76489's tones on the PSG,
loops played as asked, the GD3 tags first. Veranda Radio plays it.
`AT+VPIC` is unchanged.

It is optional: Veranda works the same with Zimodem itself.

- `VPIC.md`: the command, the reply, what it does to a picture
- `VCHIP.md`: the music command, its stream, the conversion
- `FLASHING.md`: saving the card's firmware, flashing this one over USB,
  checking it, going back
- `dist/`: the firmware built (`build.sh`)

## What is changed from Zimodem

Based on Zimodem's commit
[`a534e51`](https://github.com/bozimmerman/Zimodem/commit/a534e5129d88b8b09aa01fe17498d5cd5368569e)
(2026-10-06, Zimodem 4.0.3), whose history this repository keeps. Every
Zimodem command and behaviour is unchanged; added:

| file | |
|------|--|
| `zimodem/zvpic.ino`, `zimodem/zvpic.h` | `AT+VPIC`: the command, the connection inside the modem, the fetch (Zimodem's `WiFiClient`/`WiFiClientSecure`), the work in a FreeRTOS task |
| `zimodem/src/vpic/` | the conversion, portable C99 with no Arduino in it (`vpic.c` the pipeline, `vp_jpeg.c`, `vp_png.c`, `vp_gif.c`, `vp_bmp.c`, `miniz/` miniz's inflate) |
| `zimodem/zvchip.ino`, `zimodem/zvchip.h` | (VCHIP) `AT+VCHIP`: the command, the connection inside the modem, the fetches (with `Range`), the work in a FreeRTOS task, a 4 KB ring the X16's reading empties |
| `zimodem/src/vchip/` | (VCHIP) the music's conversion, portable C99 (VGM, VGZ through `src/vpic/miniz`'s inflate, ZSM, ZIP) |
| `zimodem/zimodem.ino` | `INCLUDE_VPIC`, `INCLUDE_VCHIP` (on), `zvpic.h`, `zvchip.h` included |
| `zimodem/zcommand.ino`, `zcommand.h` | `AT+` hands `VCHIP...` to `zvchip.ino` and `VPIC...` to `zvpic.ino` before its own commands (7 lines each) |
| `zimodem/wificlientnode.ino`, `.h` | a constructor for a connection whose other end is inside the modem (14 lines) |
| `zimodem/partitions.csv` | Zimodem's own layout (as its `esp32_prod_bin`), so a merged image keeps the settings where Zimodem keeps them |
| `build.sh` | the build for the card (`INCLUDE_CMDRX16`, ESP32 Dev Module, 4 MB) |
| `host/` | the conversion built for a PC: `vpic` (`info`, `convert`, `fetch`, `scaled`, `time`) and `test_vpic.py`, its tests against Pillow; (1.1) `vpicmodel.py`, the palettes' and T8's steps in Python, which the tests compare byte for byte, `corpus.py` their pictures, and `vpic10` (`make test`), 1.0 built from its commit, whose replies 1.1 must give unchanged |
| `host/` (VCHIP) | `vchip` (`info`, `convert`, `fetch`, `stats`), `vchipmodel.py` (the conversion in Python), `test_vchip.py` (the C byte for byte the model's; a ZIP's track by Range), `vchipfiles.py` (songs made for the tests), `vchipserve.py` (a small HTTP server with Range and a log) |
| `tools/parttable.py` | a flash image's partition table, and how to flash over it |

The firmware is 28.9 KB larger than the same Zimodem without `AT+VPIC`
(1,109,665 bytes of a 1,310,720-byte slot) and uses 16 bytes more of static
RAM; a picture's work allocates from the heap only while it runs. 1.1's app
is 1,121,376 bytes (5,136 more than 1.0's). With VCHIP 1.0 it is 1,136,928
bytes (15,552 more than 1.1's; the same static RAM); a song's work
allocates from the heap only while it runs (its file or ZIP entry, at most
112 KB, and 43 KB to inflate a VGZ).

## Building

    ./build.sh                  # the firmware, into dist/
    make -C host && make -C host test   # the conversion on a PC, its tests

## Licences

- Zimodem: Apache License 2.0 (`LICENSE`, `NOTICE`). `zvpic.ino` and
  `zvpic.h`, and the changes to Zimodem's files, are under the same licence.
- The conversions (`zimodem/src/vpic/*.c`, `*.h` but `miniz/`;
  `zimodem/src/vchip/`), `host/` and `tools/`: MIT (`LICENSE.vpic`),
  Copyright (c) 2026 Marcin Spoczynski. `zvchip.ino` and `zvchip.h`: Apache
  2.0, as `zvpic.ino`.
- miniz 3.0.2's inflate (`zimodem/src/vpic/miniz/`): MIT (its `LICENSE`),
  Copyright 2013-2014 RAD Game Tools and Valve Software, 2010-2014 Rich
  Geldreich and Tenacious Software LLC; its names given a `vp_` prefix in
  `miniz.h`, its code unchanged.

The JPEG, PNG, GIF and BMP decoders and the VGM, ZSM and ZIP readers are
this repository's own; the test songs (`host/vchipfiles.py`) are made by it. MIT and
Apache 2.0 code may be combined; the firmware as a whole is distributed under
the Apache License 2.0 with the MIT notices kept.
