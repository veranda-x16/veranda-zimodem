# Veranda Zimodem

[Zimodem](https://github.com/bozimmerman/Zimodem) for the Commander X16's
Wi-Fi card (TexElec's "Serial & ESP32 Network Card"), with one command added
for [Veranda](https://github.com/veranda-x16): `AT+VPIC`, which has the card's
ESP32 fetch a picture, decode it, make it the size the X16 shows, give it at
most 15 colours and send the X16 its tiles, ready for VERA. Veranda Web uses
it when it is there, and decodes pictures on the X16 itself when it is not.
Version 1.1 also makes a picture in up to 15 palettes of 15 colours (each
8 x 8 tile its own; Veranda Web asks for 9: 135 colours) and the full view
for the X16's 320 x 240 canvas in 236 colours; every 1.0 request is
answered byte for byte as before.

It is optional: Veranda works the same with Zimodem itself.

- `VPIC.md`: the command, the reply, what it does to a picture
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
| `zimodem/zimodem.ino` | `INCLUDE_VPIC` (on), `zvpic.h` included |
| `zimodem/zcommand.ino`, `zcommand.h` | `AT+` hands `VPIC...` to `zvpic.ino` before its own commands (7 lines) |
| `zimodem/wificlientnode.ino`, `.h` | a constructor for a connection whose other end is inside the modem (14 lines) |
| `zimodem/partitions.csv` | Zimodem's own layout (as its `esp32_prod_bin`), so a merged image keeps the settings where Zimodem keeps them |
| `build.sh` | the build for the card (`INCLUDE_CMDRX16`, ESP32 Dev Module, 4 MB) |
| `host/` | the conversion built for a PC: `vpic` (`info`, `convert`, `fetch`, `scaled`, `time`) and `test_vpic.py`, its tests against Pillow; (1.1) `vpicmodel.py`, the palettes' and T8's steps in Python, which the tests compare byte for byte, `corpus.py` their pictures, and `vpic10` (`make test`), 1.0 built from its commit, whose replies 1.1 must give unchanged |
| `tools/parttable.py` | a flash image's partition table, and how to flash over it |

The firmware is 28.9 KB larger than the same Zimodem without `AT+VPIC`
(1,109,665 bytes of a 1,310,720-byte slot) and uses 16 bytes more of static
RAM; a picture's work allocates from the heap only while it runs. 1.1's app
is 1,121,376 bytes (5,136 more than 1.0's).

## Building

    ./build.sh                  # the firmware, into dist/
    make -C host && make -C host test   # the conversion on a PC, its tests

## Licences

- Zimodem: Apache License 2.0 (`LICENSE`, `NOTICE`). `zvpic.ino` and
  `zvpic.h`, and the changes to Zimodem's files, are under the same licence.
- The conversion (`zimodem/src/vpic/*.c`, `*.h` but `miniz/`), `host/` and
  `tools/`: MIT (`LICENSE.vpic`), Copyright (c) 2026 Marcin Spoczynski.
- miniz 3.0.2's inflate (`zimodem/src/vpic/miniz/`): MIT (its `LICENSE`),
  Copyright 2013-2014 RAD Game Tools and Valve Software, 2010-2014 Rich
  Geldreich and Tenacious Software LLC; its names given a `vp_` prefix in
  `miniz.h`, its code unchanged.

The JPEG, PNG, GIF and BMP decoders are this repository's own. MIT and
Apache 2.0 code may be combined; the firmware as a whole is distributed under
the Apache License 2.0 with the MIT notices kept.
