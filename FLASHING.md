# Flashing Veranda Zimodem onto the Wi-Fi card

Veranda Zimodem is optional. Veranda works the same without it; with it,
Veranda Web's pictures are made by the card's ESP32 instead of the X16 (see
`VPIC.md`), and Veranda Radio plays chip music from the web: the ESP32 turns
VGM, VGZ and ZSM songs into register writes for the X16's own YM2151 and PSG
(see `VCHIP.md`). Veranda Zimodem 1.1 also checks the server's certificate
on every TLS connection the card makes (Veranda Ask, mail, https pages),
and can secure a plain mail connection with STARTTLS (see `TLS.md`). This page shows how to save the firmware the card has now, put
Veranda Zimodem on it over USB, check it, and go back.

The firmware is for TexElec's "Serial & ESP32 Network Card" for the Commander
X16 (an ESP32-WROOM-32U module, Zimodem preinstalled). It is built with
Zimodem's own Commander X16 settings (`INCLUDE_CMDRX16`: the card's UART pins,
115,200 baud, RTS/CTS) and Zimodem's own partition table (4 MB of flash).

## What you need

- A computer with Python 3 and esptool:

      python3 -m pip install esptool

  (`esptool.py version` should say 4.x.)
- A USB cable from the computer to the card's ESP32. TexElec's product page
  does not describe the card's USB wiring. If the card has a USB socket, use
  it. If it has none, a USB-to-serial adapter (3.3 V) on the ESP32's RX0/TX0
  and GPIO0 does the same, as for any ESP32 module.
- From `dist/` in this repository:
  - `veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1.bin`: the firmware (the app, at `0x10000`)
  - `boot_app0.bin`: the OTA selector (at `0xe000`)
  - `veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1-merged.bin`: everything in one file (at `0x0`)
  - `bootloader.bin`, `partitions.bin`: the merged file's other parts
  - `veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1.sha256`: their checksums (`sha256sum -c`)
- `tools/parttable.py` from this repository.

## 1. Find the port

Plug the card in, then:

| system | the port |
|--------|----------|
| Linux | `/dev/ttyUSB0` (CP210x, CH340) or `/dev/ttyACM0`: `ls /dev/ttyUSB* /dev/ttyACM*` before and after plugging in. You may need to be in the `dialout` (Debian, Ubuntu) or `uucp` (Arch) group. |
| macOS | `/dev/cu.usbserial-...` or `/dev/cu.SLAB_USBtoUART`: `ls /dev/cu.*` |
| Windows | `COM3`, `COM4`...: Device Manager, "Ports (COM & LPT)" |

The examples below use `/dev/ttyUSB0`; put your port in its place.

Check that esptool can talk to the ESP32:

    esptool.py --port /dev/ttyUSB0 chip_id
    esptool.py --port /dev/ttyUSB0 flash_id

`flash_id` prints "Detected flash size". If esptool says it cannot connect
("Failed to connect to ESP32: No serial data received"), the card's USB has
no automatic reset into the ESP32's loader: hold the card's BOOT button (the
ESP32's GPIO0) while you press its RESET (EN) button, let go of RESET, then of
BOOT, and run the command again. If the card has no buttons, the X16 may need
to be switched off and on while GPIO0 is held low.

## 2. Save the firmware the card has now

This copies the whole flash: the firmware, its settings (your Wi-Fi network
and password, the baud rate) and everything else. Keep the file.

    esptool.py --port /dev/ttyUSB0 --baud 460800 read_flash 0 0x400000 backup.bin

For a card whose `flash_id` said 8 MB, use `0x800000`; 16 MB, `0x1000000`.
If 460,800 baud gives errors, leave `--baud 460800` out (115,200: slower).

It takes about a minute at 460,800 baud. Then look at its partitions:

    python3 tools/parttable.py backup.bin dist/veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1.bin

## 3. Flash Veranda Zimodem

**If `parttable.py` says "write the app at 0x10000 and boot_app0.bin at
0xe000"** (the card has the usual layout; Zimodem's own builds have it):

    esptool.py --port /dev/ttyUSB0 --baud 460800 write_flash \
        0xe000 dist/boot_app0.bin \
        0x10000 dist/veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1.bin

This leaves the card's bootloader, its partition table and its settings
alone: it keeps its Wi-Fi network. (`boot_app0.bin` makes the ESP32 start the
firmware at `0x10000`, also when an earlier update over the air put the old
one in the second slot.)

**Otherwise** (another layout, or no table), write everything:

    esptool.py --port /dev/ttyUSB0 --baud 460800 write_flash 0x0 dist/veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1-merged.bin

The settings may then be lost: set the Wi-Fi up again in Veranda Term
(`AT+CONFIG`, or `ATW"network,password"`, then `AT&W`).

esptool resets the ESP32 when it has finished ("Hard resetting via RTS pin").
If the card does not restart, press its RESET button, or switch the X16 off
and on.

## 4. Check it

In Veranda Term (the network card, its first port at `$9FE0`):

    ATI

shows Zimodem's banner as before (Zimodem 4.0.3; the card's own firmware may
have been 4.0.2). Then:

    AT+VPIC?

answers

    VPIC 1.1 GIF JPEG PNG BMP T4 T8
    OK

Stock Zimodem answers `ERROR` here: that is how Veranda Web tells them apart.
And

    AT+VCHIP?

answers

    VCHIP 1.0 VGM VGZ ZSM ZIP YM2151 SN76489
    OK

(stock Zimodem and Veranda Zimodem 1.0 and 1.1: `ERROR`; Veranda Radio then
says it needs this firmware). And

    AT+VTLS?

answers (Veranda Zimodem 1.1)

    VTLS 1.1 VERIFY=1 CLOCK=1 ROOTS=113 2026-12-03 STARTTLS
    LAST 0 - no TLS connection yet
    OK

(`CLOCK=0` for the first seconds after the card starts, until it has the
time from the network; firmware before 1.1: `ERROR`). Every other command
is Zimodem's own.

In Veranda Web, open a page with pictures: they appear much sooner. File >
Settings, "Pictures made by the modem", is Automatic (the default); Off makes
Veranda Web decode every picture on the X16 as before, firmware or not.

## Updating from 1.0 to 1.1

A card that has Veranda Zimodem 1.0 is updated the same way as above:
write `boot_app0.bin` at `0xe000` and the new app at `0x10000` (step 3's
first command, with the `vpic1.1` file). The card keeps its settings and
its Wi-Fi network. A backup first is still a good idea (step 2). Then
`AT+VPIC?` answers `VPIC 1.1 GIF JPEG PNG BMP T4 T8`.

1.1 answers every request 1.0 knew exactly as 1.0 did; Veranda Web asks
for the new forms (pictures in up to 9 palettes, the full view in 236
colours) only when the card says 1.1. 1.0's files stay in `dist/` for a
card that should keep it.

## Updating from 1.1 to VCHIP 1.0

A card that has Veranda Zimodem 1.0 or 1.1 is updated the same way: step 3's
first command (`boot_app0.bin` at `0xe000`, the app at `0x10000`), with the
`veranda-zimodem-4.0.3-vpic1.1-vchip1.0.bin` file. The card keeps its settings and its Wi-Fi network; a backup
first (step 2) is still a good idea. Then `AT+VCHIP?` answers as in step 4,
and `AT+VPIC?` still answers `VPIC 1.1 GIF JPEG PNG BMP T4 T8`: the pictures
are made exactly as by 1.1. 1.1's files stay in `dist/` for a card that
should keep it.

## Updating to Veranda Zimodem 1.1 (TLS)

A card with any earlier Veranda Zimodem (or stock Zimodem with the usual
layout) is updated the same way: step 3's first command (`boot_app0.bin`
at `0xe000`, the app at `0x10000`), with the
`veranda-zimodem-4.0.3-vpic1.1-vchip1.0-vtls1.1.bin` file. The card keeps
its settings and its Wi-Fi network; a backup first (step 2) is still a
good idea. `AT+VPIC` and `AT+VCHIP` answer as before. Then `AT+VTLS?`
answers as in step 4, and every TLS connection checks the server's
certificate: a server with a private or self-signed certificate (one of
your own) needs `AT+VTLS=0` (and `AT&W` to keep it; `TLS.md`). The
earlier versions' files stay in `dist/`.

## 5. Go back

To what the card had: the whole backup, at `0x0`:

    esptool.py --port /dev/ttyUSB0 --baud 460800 write_flash 0x0 backup.bin

This puts back the old firmware and its settings exactly. Or flash stock
Zimodem from TexElec's or Zimodem's downloads (Zimodem's
`esp32_prod_bin` has its bootloader and partitions; its app is built from
https://github.com/bozimmerman/Zimodem with `INCLUDE_CMDRX16` for this card).

## Building it yourself

    ./build.sh

needs `arduino-cli` with the esp32 core 2.0.17 and esptool (see the top of
`build.sh`). The files land in `dist/`, with their SHA-256 sums.

## Privacy

With Veranda Zimodem, the card fetches a picture itself, from the address in
the page, as Veranda Web would have fetched it through the card anyway: the
same server sees the same request (its User-Agent says the pictures are made
by the modem). Nothing goes anywhere else. For Veranda Radio the card fetches
the song you chose, from the address in the station (a ZIP of songs: its
end, then the one track, by HTTP ranges, with the next track's when it
follows in the file, kept for the next song; never the whole pack: a
server that sends on to the file's end is cut off once the asked bytes
have come), with the
User-Agent `VerandaRadio/1.0 (Commander X16; chip music by the modem)`. https pictures and songs use
the card's TLS, as `ATCS`: from Veranda Zimodem 1.1 the server's certificate
is checked against Mozilla's roots (`TLS.md`); earlier versions, and stock
Zimodem, encrypt but do not check it.
