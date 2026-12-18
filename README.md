# Veranda Zimodem

[Zimodem](https://github.com/bozimmerman/Zimodem) for the Commander X16's
Wi-Fi card (TexElec's "Serial & ESP32 Network Card"), with commands added
for [Veranda](https://github.com/veranda-x16). The first, `AT+VPIC`, has the card's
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

Veranda Zimodem 1.1 makes TLS safe for passwords and API keys: every TLS
connection of the card (`ATCS`, `ATDS`, https fetches, `AT+VPIC`,
`AT+VCHIP`) checks the server's certificate chain against Mozilla's roots
(of 2026-12-03, built in), the name dialled, and the dates (the card's
clock set by SNTP); Zimodem's TLS encrypted but accepted any certificate.
`AT+VTLS=0` turns checking off for servers with a private certificate
(`AT+VTLS=NEXT0`: for the next `ATCS`/`ATDS` only),
`AT+VTLS?` reports it, and `AT+VTLS=STARTTLS` secures a plain connection
in place (SMTP on 587, IMAP on 143).

Veranda Zimodem 1.2 (VFILE 1.0) adds `AT+VFILE`, which shares the X16's
SD card with the computers on the same network while Veranda File Share
runs on the X16: the ESP32 runs a small web server (a page for any
browser, and an HTTP API that Veranda's `x16share.py` uses for backups
and for pushing a package onto the card) and passes each request to the
X16 in frames with a CRC-32 over the serial line, at up to 460800 baud.
A PIN shown on the X16 guards every request, and only the local network
is answered.
VMP3 1.0 adds `AT+VMP3`, internet radio: the ESP32 fetches an MP3 station
(Icecast or SHOUTcast, http or https, a PLS or M3U playlist naming one),
decodes it (minimp3), mixes it to mono, filters and resamples it to VERA's
PCM rate, and sends it as IMA ADPCM at the rate the X16 plays it, with the
station's titles (ICY metadata). Veranda Radio plays it on VERA's PCM. AAC,
Ogg and HLS stations are refused with the reason (no permissive decoder).
VMP3 1.1 adds the fast link, `AT+VMP3=<rate>`: the same reply in frames with
a CRC-32 the X16 asks for one at a time, at up to 921600 baud, which makes
room for 16 kHz sound. VMP3 1.2, in Veranda Zimodem 1.2, adds 16-bit PCM
(format 3, the low byte first, as VERA takes it) and VERA's rates up to
vrate 128 (48,828 Hz) for every format, on the fast link and on a
connection alike; `AT+VMP3?` says `PCM16 RATE128` for them. What a rate and
format need of the serial line is in `MP3.md` (PCM16 above vrate 87 is more
than 921600 baud carries; the X16 chooses). Everything of 1.0 and 1.1 is
answered as before. Veranda Radio uses it for its MP3 stations.

It is optional: Veranda works the same with Zimodem itself.

- `VPIC.md`: the command, the reply, what it does to a picture
- `VCHIP.md`: the music command, its stream, the conversion
- `TLS.md`: (1.1) what is checked, the clock, the roots, `AT+VTLS`, STARTTLS
- `FILES.md`: (1.2) `AT+VFILE`, the frames on the serial line, the web
  server's API, the speed
- `MP3.md`: (VMP3) internet radio: `AT+VMP3`, its reply, the decoding, what the X16 does
- `FLASHING.md`: saving the card's firmware, flashing this one over USB,
  checking it, going back
- `dist/`: the firmware built (`build.sh`)

## What is changed from Zimodem

Based on Zimodem's commit
[`a534e51`](https://github.com/bozimmerman/Zimodem/commit/a534e5129d88b8b09aa01fe17498d5cd5368569e)
(2026-10-06, Zimodem 4.0.3), whose history this repository keeps. Every
Zimodem command and behaviour is unchanged, but for one in 1.1: a TLS
connection checks the server's certificate (`AT+VTLS=0`: as Zimodem, not);
added:

| file | |
|------|--|
| `zimodem/zvpic.ino`, `zimodem/zvpic.h` | `AT+VPIC`: the command, the connection inside the modem, the fetch (Zimodem's `WiFiClient`/`WiFiClientSecure`), the work in a FreeRTOS task |
| `zimodem/src/vpic/` | the conversion, portable C99 with no Arduino in it (`vpic.c` the pipeline, `vp_jpeg.c`, `vp_png.c`, `vp_gif.c`, `vp_bmp.c`, `miniz/` miniz's inflate) |
| `zimodem/zvchip.ino`, `zimodem/zvchip.h` | (VCHIP) `AT+VCHIP`: the command, the connection inside the modem, the fetches (with `Range`), the work in a FreeRTOS task, a 4 KB ring the X16's reading empties |
| `zimodem/src/vchip/` | (VCHIP) the music's conversion, portable C99 (VGM, VGZ through `src/vpic/miniz`'s inflate, ZSM, ZIP) |
| `zimodem/zvtls.ino`, `zimodem/zvtls.h` | (1.1) `AT+VTLS`; `VTlsClient`, the TLS client every TLS connection now uses (a `WiFiClient` socket with `src/vtls` on it) in place of `WiFiClientSecure` with `setInsecure()`; STARTTLS on a node; the ESP32's clock by SNTP; the setting's file `/zveranda.txt` |
| `zimodem/src/vtls/` | (1.1) the TLS, portable C99 on mbedtls: `vtls.c` (the session, the verify callback that anchors a chain at any certificate a root signed, the dates, the name, the command's parsing), `vt_roots.c` (Mozilla's 113 roots, generated) |
| `zimodem/zimodem.ino` | `INCLUDE_VPIC`, `INCLUDE_VCHIP`, `INCLUDE_VMP3`, (1.1) `INCLUDE_VTLS` (on), (1.2) `INCLUDE_VFILE` (on), `zvpic.h`, `zvchip.h`, `zvmp3.h`, `zvtls.h`, `zvfile.h` included; (1.1) SNTP started after the settings are loaded; (1.2) the loop task's stack 12 KB (the ESP32 core's 8 KB was too little for `AT+VFILE`), the serial receive buffer sized before `begin()` |
| `zimodem/zcommand.ino`, `zcommand.h` | `AT+` hands `VCHIP...` to `zvchip.ino`, `VPIC...` to `zvpic.ino`, `VMP3...` to `zvmp3.ino`, (1.1) `VTLS...` to `zvtls.ino` and (1.2) `VFILE...` to `zvfile.ino` before its own commands (7 lines each); (1.1) `AT&W` also saves, `ATZ` reloads and `AT&F` removes `AT+VTLS`'s setting; a failed `ATC`/`ATD` prints the TLS reason |
| `zimodem/zvmp3.ino`, `zimodem/zvmp3.h` | (VMP3) `AT+VMP3`: the command, the connection inside the modem, the station's fetch (plain or TLS), the decoding in a FreeRTOS task, a 16 KB ring the X16's reading empties |
| `zimodem/src/vmp3/` | (VMP3) portable C99: HTTP/ICY, playlists, reconnects, minimp3 (CC0), the resampler and low-pass to VERA's rate, IMA ADPCM; `host/vmp3.c`, `vmp3model.py`, `test_vmp3.py`, `vmp3serve.py`, `vmp3files.py` its tests on a PC |
| `zimodem/wificlientnode.ino`, `.h` | a constructor for a connection whose other end is inside the modem (14 lines); (1.1) `createWiFiClient(true)` makes a `VTlsClient`, `startTls()` declared |
| `zimodem/proto_ftp.ino` | (1.1) the FTPS data connection checks the control connection's name, not the address PASV gave |
| `zimodem/zvfile.ino`, `zimodem/zvfile.h` | (1.2) `AT+VFILE`: the mode, the serial rate changed and put back, the `WiFiServer` while the mode lasts |
| `zimodem/src/vfile/` | (1.2) the file sharing, portable C99: `vfile.c` (the frames, the session, HTTP, the PIN, the names, the listing's parsing), `page.html` (the page; `host/vfpage.py` makes `vf_page.h` of it) |
| `zimodem/partitions.csv` | Zimodem's own layout (as its `esp32_prod_bin`), so a merged image keeps the settings where Zimodem keeps them |
| `build.sh` | the build for the card (`INCLUDE_CMDRX16`, ESP32 Dev Module, 4 MB) |
| `host/` | the conversion built for a PC: `vpic` (`info`, `convert`, `fetch`, `scaled`, `time`) and `test_vpic.py`, its tests against Pillow; (1.1) `vpicmodel.py`, the palettes' and T8's steps in Python, which the tests compare byte for byte, `corpus.py` their pictures, and `vpic10` (`make test`), 1.0 built from its commit, whose replies 1.1 must give unchanged |
| `host/` (VCHIP) | `vchip` (`info`, `convert`, `fetch`, `stats`), `vchipmodel.py` (the conversion in Python), `test_vchip.py` (the C byte for byte the model's; a ZIP's track by Range), `vchipfiles.py` (songs made for the tests), `vchipserve.py` (a small HTTP server with Range and a log) |
| `host/` (1.1) | `vtls_test.c` and `test_vtls.py` (`make test-vtls`; `VTLS_NET=1` for real servers): `src/vtls` against a PC's mbedtls 3 |
| `host/` (1.2) | `vfile` (`unit`; `card`, the core with a real web server and a TCP socket for the serial line), `vfilex16.py` (the X16's side in Python on a folder), `test_vfile.py` (`make test-vfile`) |
| `tools/parttable.py` | a flash image's partition table, and how to flash over it |
| `tools/gen_crt_bundle.py`, `tools/cacert.pem` | (1.1) the roots: curl's copy of Mozilla's root store, and the script that makes `vt_roots.c` from it |

The firmware is 28.9 KB larger than the same Zimodem without `AT+VPIC`
(1,109,665 bytes of a 1,310,720-byte slot) and uses 16 bytes more of static
RAM; a picture's work allocates from the heap only while it runs. 1.1's app
is 1,121,376 bytes (5,136 more than 1.0's). With VCHIP 1.0 it is 1,136,928
bytes (15,552 more than 1.1's; the same static RAM); a song's work
allocates from the heap only while it runs (its file or ZIP entry, at most
112 KB, and 43 KB to inflate a VGZ). Veranda Zimodem 1.1's app is
1,193,168 bytes (54,400 more than VCHIP 1.0's: 51,582 of them the roots;
120 bytes more static RAM); a TLS connection allocates its session from
the heap as before (some 40 KB), and `AT+VPIC`'s and `AT+VCHIP`'s tasks
have 2 KB more stack each while they run. Veranda Zimodem 1.2's app is
1,215,040 bytes (21,872 more than 1.1's, 7 KB of them the page; its static
RAM 57,216 bytes); `AT+VFILE`'s mode allocates its state (some 14 KB) from the
heap only while it lasts, and asks for 24 KB more free before it starts.
With VMP3 1.2 the app is 1,248,048 bytes; a station's decoding allocates
from the heap only while it plays (the decoder and resampler 23 to 35 KB
by the rate, the task's stack 26 KB, the ring 16 KB; `MP3.md`).

## Building

    ./build.sh                  # the firmware, into dist/
    make -C host && make -C host test   # the conversion on a PC, its tests
    make -C host test-vtls      # (1.1) the TLS on a PC (needs mbedtls 3; VTLS_NET=1 for real servers)
    make -C host test-vfile     # (1.2) the file sharing's core on a PC
    make -C host test-vmp3      # (VMP3) the radio's pipeline on a PC
    make -C host test-vmlink    # (VMP3) the fast link's frames on a PC

## Licences

- Zimodem: Apache License 2.0 (`LICENSE`, `NOTICE`). `zvpic.ino` and
  `zvpic.h`, and the changes to Zimodem's files, are under the same licence.
- The conversions (`zimodem/src/vpic/*.c`, `*.h` but `miniz/`;
  `zimodem/src/vchip/`), `host/` and `tools/`: MIT (`LICENSE.vpic`),
  Copyright (c) 2026 Marcin Spoczynski. `zvchip.ino` and `zvchip.h`: Apache
  2.0, as `zvpic.ino`.
- (1.1) `zimodem/src/vtls/vtls.c`, `vtls.h`, `host/vtls_test.c`,
  `host/test_vtls.py` and `tools/gen_crt_bundle.py`: MIT (`LICENSE.vpic`),
  Copyright (c) 2026 Marcin Spoczynski. `zvtls.ino` and `zvtls.h`: Apache
  2.0, as `zvpic.ino`. The bundle's form (each root's subject and key,
  sorted by subject) is ESP-IDF's x509 certificate bundle's (Apache 2.0,
  Espressif Systems); the code is this repository's own.
- (1.2) `zimodem/src/vfile/`, `host/vfile.c`, `host/vfilex16.py`,
  `host/test_vfile.py` and `host/vfpage.py`: MIT (`LICENSE.vpic`),
  Copyright (c) 2026 Marcin Spoczynski. `zvfile.ino` and `zvfile.h`:
  Apache 2.0, as `zvpic.ino`.
- (VMP3) `zimodem/src/vmp3/` but `minimp3/`, `tools/gen_vmp3_proto.py`,
  `host/vmp3*` and `host/vmlink.c`, `host/test_vmlink.py`: MIT
  (`LICENSE.vpic`), Copyright (c) 2026 Marcin Spoczynski. `zvmp3.ino` and
  `zvmp3.h`: Apache 2.0, as `zvpic.ino`. minimp3 (`zimodem/src/vmp3/minimp3/`,
  unchanged): CC0 1.0.
- (1.1) The root certificates (`tools/cacert.pem` and the subjects and keys
  in `zimodem/src/vtls/vt_roots.c`): Mozilla's root store, under the
  Mozilla Public License 2.0, as extracted by curl's `mk-ca-bundle.pl`.
- miniz 3.0.2's inflate (`zimodem/src/vpic/miniz/`): MIT (its `LICENSE`),
  Copyright 2013-2014 RAD Game Tools and Valve Software, 2010-2014 Rich
  Geldreich and Tenacious Software LLC; its names given a `vp_` prefix in
  `miniz.h`, its code unchanged.

The JPEG, PNG, GIF and BMP decoders and the VGM, ZSM and ZIP readers are
this repository's own; the test songs (`host/vchipfiles.py`) are made by it. MIT and
Apache 2.0 code may be combined; the firmware as a whole is distributed under
the Apache License 2.0 with the MIT notices kept, and (1.1) with Mozilla's
root certificate data under the MPL 2.0 (its source: `tools/cacert.pem`).
