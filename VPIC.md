# AT+VPIC: pictures made ready for the Commander X16

Veranda Zimodem is [Zimodem](https://github.com/bozimmerman/Zimodem) with one
command added, `AT+VPIC`. Every other command behaves exactly as Zimodem's
own. With it, the Wi-Fi card's ESP32 fetches a picture from the web, decodes
it, makes it the size the X16 will show, gives it at most 15 colours and sends
the X16 its 4 bpp tiles, ready for VERA's tile mode. Veranda Web uses it when
it is there; without it Veranda Web decodes pictures on the X16 as before.

Version 1.1 adds two forms of reply, asked for by new fields only: tiles in
several palettes (up to 15 of 15 colours, each tile its own; Veranda Web asks
for up to 9: 135 colours), and one byte a pixel for the X16's 320 x 240
canvas (236 colours). Every request 1.0 knows is answered by 1.1 byte for
byte as by 1.0; only the line `AT+VPIC?` answers says 1.1.

The name has a `V` for Veranda and nothing like it is in Zimodem's `AT+`
commands (`CONFIG`, `SHELL`, `HOSTCM`, `COMET64`, `1650`, `1660`, `1670`,
`IRC`, `SLIP`, `PPP`, `PING`, `PRINT`). Stock Zimodem answers `AT+VPIC...`
with `ERROR`, which is how a program tells the two apart.

## Asking whether it is there

    AT+VPIC?
    VPIC 1.1 GIF JPEG PNG BMP T4 T8
    OK

(1.0's: `VPIC 1.0 GIF JPEG PNG BMP T4`. A program reads the version from
the line's first word after `VPIC`: 1.1 or later has what this page marks
1.1.)

The same through a connection, for programs that read the modem's answers
only as connections' data (Veranda's vrnet):

    AT+VPIC"?:0"
    CONNECT 3
    (XON) [ 3 33 crc ] VPIC 1.1 GIF JPEG PNG BMP T4 T8 CR LF
    (XON) NO CARRIER 3

Stock Zimodem answers both with `ERROR`. As everywhere in Zimodem, spaces
between commands are skipped: Veranda's vrnet sends `AT +VPIC"?:0"`.

## Asking for a picture

    AT+VPIC"<maxw>,<maxh>,<maxtiles>,<colours>,T4,<bg>,<fit>:<urllen>"
    AT+VPIC"<maxw>,<maxh>,<maxtiles>,<colours>,T4,<bg>,<fit>,<palettes>:<urllen>"     (1.1)
    AT+VPIC"<maxw>,<maxh>,<maxtiles>,<colours>,T8,<bg>,<fit>[,<margin>]:<urllen>"   (1.1)

| field      | meaning |
|------------|---------|
| `maxw`     | the widest the picture may be shown, 1-2040 pixels |
| `maxh`     | the tallest, 0-2040 (0: no limit) |
| `maxtiles` | the most 8x8 tiles it may take, 0-65535 (0: no limit) |
| `colours`  | 1-15 (T4: in each palette); T8: 2-236 |
| `T4`       | the reply's form: 4 bpp 8x8 tiles; (1.1) `T8`: one byte a pixel, the whole `maxw` x `maxh` box (`maxh` 1-2040) |
| `bg`       | three hex digits, `RGB` (VERA's 12 bits): what transparent pixels show |
| `fit`      | `S`: more tiles than `maxtiles`: made smaller (by 15/16 at a time) until it fits; `R`: refused (status 8) |
| `palettes` | (1.1, T4) 1-15: each tile may have a palette of its own, of these many; the reply is of form 2 (below), also for 1 |
| `margin`   | (1.1, T8) three hex digits: the box's colour around a picture that does not fill it (default `bg`) |
| `urllen`   | the URL's length, 8-1024 bytes |

The modem answers `CONNECT <id>` (the new connection is the current one, as
after `ATC`), or `ERROR` (the numbers are wrong, the Wi-Fi is not connected,
or another picture is being made: one at a time). The next `urllen` bytes
written to the connection (`ATT<n>`, any number of them) are the picture's
URL, `http://` or `https://` (the modem's TLS, as `ATCS`: from Veranda
Zimodem 1.1 the certificate is checked, `TLS.md`; earlier firmware did not
check it). The modem then fetches it, converts
it, and the connection's data is the reply; when all of it has been read the
connection reports `NO CARRIER <id>`. `ATH<id>` at any time stops the work
and frees its memory. While the modem works, the X16 goes on as usual: an
XON is answered `[ id 0 0 ]` until the reply comes.

The request the modem sends is

    GET <path> HTTP/1.1
    Host: <host>
    User-Agent: VerandaWeb/1.0 (Commander X16; pictures by the modem)
    Accept: image/gif, image/jpeg, image/png, image/bmp
    Accept-Encoding: identity
    Connection: close

Redirects (301, 302, 303, 307, 308) are followed, 6 at most. A
`Content-Length` or chunked body, or one ending at the connection's close.

Veranda Web asks `368,512,912,15,T4,FFF,R` for a picture in a page (the
reader's column, 64 tile rows; more than 912 tiles: the placeholder, "click
to show it") and `624,408,912,15,T4,FFF,S` for the full view. With 1.1 it
asks `368,512,912,15,T4,FFF,R,<n>` (n the palette rows it gives the
picture, 1-9) and, for the full view, `320,240,0,236,T8,FFF,S,223` (the
canvas of Veranda Pictures; the margin `$223`, its theatre).

## The reply

All numbers low byte first.

| offset | bytes | |
|--------|-------|--|
| 0  | 2  | `VP` |
| 2  | 1  | version, 1 |
| 3  | 1  | status (below) |
| 4  | 1  | kind: 1 GIF, 2 JPEG, 3 PNG, 4 BMP (0: not known) |
| 5  | 1  | flags: 1 progressive or interlaced, 2 its own colours (no diffusion), 4 it had transparency |
| 6  | 2  | the picture's width |
| 8  | 2  | its height |
| 10 | 2  | the width shown |
| 12 | 2  | the height shown |
| 14 | 1  | tiles across, `(width shown + 7) / 8` |
| 15 | 1  | tiles down |
| 16 | 1  | colours used, 1-15 |
| 17 | 1  | 0 |
| 18 | 2  | the HTTP status |
| 20 | 4  | the file's bytes |
| 24 | 4  | the tiles' bytes, `tiles across x tiles down x 32` (0 unless status 0) |
| 28 | 2  | a detail: status 3, the most the modem holds (KB); status 7, the memory wanted (KB) |
| 30 | 2  | 0 |
| 32 | 30 | the palette: 15 colours, each VERA's 2 bytes (`G << 4 \| B`, then `R`): the X16's palette entries 1-15 of the picture's palette row (entry 0 is left to the program: the page's paper) |
| 62 | n  | the tiles, tile row by tile row from the top; in a tile row its tiles left to right; a tile 32 bytes, its 8 pixel rows of 4 bytes, the first pixel in the high nibble. A pixel is 1-15, its palette entry; 0 only outside the picture (the right and bottom edges of the last tiles) |
| 62 + n | 4 | CRC-32 (zlib's) of every byte before it |

The X16 can put a tile row's `tiles across x 32` bytes straight into VRAM at
its first tile (VERA's address increment 1), and the palette's 30 bytes
straight at `$1FA00 + 32 x row + 2`.

| status | |
|--------|--|
| 0  | the picture follows |
| 1  | the server's status was not 200 (offset 18) |
| 2  | no connection, a name not found, or the connection was lost |
| 3  | the file is larger than the modem can hold |
| 4  | not a picture the modem knows |
| 5  | a kind it can't decode: arithmetic-coded, lossless or 12-bit JPEG, CMYK JPEG, RLE BMP |
| 6  | the file is damaged or cut short |
| 7  | not enough memory for this picture |
| 8  | more tiles than `maxtiles` (fit `R`); the sizes are given |
| 9  | larger than 16,384 pixels across or down |
| 10 | (not sent: a request with wrong numbers is `ERROR`) |
| 11 | the server stopped sending (20 s) |
| 12 | (not sent: busy is `ERROR`) |
| 13 | stopped |

A reply that stops short (the connection closes before its CRC) means the
conversion failed after its header was sent; the X16 should treat it as a
failure.

## (1.1) The reply of form 2

A request with an eighth field, or of form `T8`, has a reply of form 2: the
same 62-byte header with these differences, then what the form has, then
the CRC-32 as before. A status other than 0 is the header alone and its CRC,
as in 1.0, with the version 2.

| offset | bytes | form 2 |
|--------|-------|--|
| 2  | 1  | version, 2 |
| 14 | 2  | T4: tiles across and down; T8: 0 |
| 16 | 1  | T4: the most colours in a palette (1-15); T8: the colours (1-236) |
| 17 | 1  | T4: the palettes used, 1 to `palettes` (fewer when fewer serve: a picture of 15 colours or fewer is one, its own); T8: 0 |
| 24 | 4  | the bytes between the header and the CRC |
| 30 | 1  | the form: 4 or 8 |
| 32 | 30 | T4: the first palette (as 1.0's); T8: 0 |

**T4** after the header:

| bytes | |
|-------|--|
| (palettes used - 1) x 30 | the other palettes, as the first: 15 colours of VERA's 2 bytes each (a palette of fewer colours: 0 after them) |
| tiles across x tiles down | each tile's palette, 0 to palettes used - 1, tile row by tile row |
| tiles across x tiles down x 32 | the tiles, as 1.0's; a pixel 1-15 is an entry of its tile's palette |

The X16 puts palette p at palette row `r + p` (entries 1-15) and each tile's
map entry gets the row `r + ` its palette.

**T8** after the header:

| bytes | |
|-------|--|
| colours x 2 | the colours in VERA's 2 bytes, colour 0 first |
| maxw x maxh | the box's pixels, row by row from the top, one byte each: the X16's palette entry of its colour: colour 0 is entry 16, colour c (1-235) entry 20 + c (entries 17-20 are the mouse pointer's in Veranda's canvas). The picture is in the box's middle, `(maxw - width shown) / 2` from its left, `(maxh - height shown) / 2` from its top |

A picture that does not fill the box: colour 0 is `margin` and the picture
has the others (`colours` - 1 of them); one that fills it has all `colours`.
The X16 can write the colours at `$1FA20` (colour 0) and `$1FA2A` (colour 1
on), and the pixels from VERA's `$02800` on with an increment of 1.

## What it does to a picture

The conversion is `zimodem/src/vpic`, portable C99 with no Arduino in it, so
the same code is built for the PC (`host/vpic`): the tests compare it with
Pillow, and Veranda's gates use it as the modem's stand-in, so what they
check is what the ESP32 sends.

1. **Decoded** a row at a time. GIF: the first frame on its logical screen,
   the transparent colour as `bg`, interlaced frames' rows as they come.
   JPEG: baseline, extended and progressive, Huffman coded, greyscale or
   YCbCr (or Adobe RGB), any sampling, restart markers; decoded at 1/2, 1/4
   or 1/8 size when the picture is shown at less than half its size (the
   inverse DCT of the block's lowest frequencies); a progressive picture
   keeps those coefficients a block, and a 64-bit mask of which are not zero,
   until its last scan, and has fewer of them (a smaller decode) when the
   memory is short. PNG: every colour type and depth, palettes and tRNS,
   Adam7, alpha over `bg`; zlib by miniz's tinfl. BMP: 1, 2, 4, 8, 16, 24 and
   32 bits, BI_RGB and BI_BITFIELDS. Interlaced pictures (Adam7, interlaced
   GIF) are decoded in bands of rows that fit the memory, once per band.
2. **Made smaller** to the size `vp_fit` gives (Veranda Web's own rule:
   `maxw` first, then `maxh`, then the tiles), never larger: each output
   pixel the mean of the source pixels it covers, parts of pixels weighted
   by how much of them it covers (integer arithmetic, rounded).
3. **Its colours**: the picture is decoded a second time. In the first pass
   its colours are counted, rounded to VERA's 4 bits a channel (a histogram
   of 4,096 cells). With `colours` or fewer, those are its palette, in the
   order they came, and each pixel is its own (a logo, a drawing). Otherwise
   median cut to `colours` boxes (the box with the most pixels cut on its
   longest side at its median), each box's colour the mean of its pixels,
   and in the second pass Floyd-Steinberg diffusion, left to right, the
   nearest colour by a weighted distance (3 R, 4 G, 2 B).
4. **Tiles**: every 8 rows, the tile row's tiles to the reply.

(1.1) **Several palettes** (T4 with `palettes` 2 or more; a picture of
`colours` or fewer colours is one palette, its own, as in 1.0):

1. In the first pass each tile's pixels (their 12-bit colours) are summed up
   in 6 colours or fewer: median cut of the tile's own colours (the box with
   the most pixels cut on its longest side, green, red, blue first when
   equal, after the colour whose pixels with those before it reach half the
   box's), each box the mean of its colours by their pixels.
2. The tiles are grouped: median cut of the tiles' mean colours (by their
   pixels) to `palettes` groups. Then, at most 6 rounds: each group's palette
   is median cut of its tiles' colours to `colours` (as 1.0's palette), each
   tile goes to the palette that serves it best (the sum over its colours of
   their pixels times the distance to the palette's nearest colour, 3 R, 4 G,
   2 B), and a group left empty begins again with the tile served worst; until
   no tile moves. The groups left are the palettes, in order.
3. In the second pass Floyd-Steinberg as 1.0's, over the whole picture (the
   error goes on across the tiles' borders), each pixel the nearest colour of
   its tile's palette.

The tiles' sums take 19 bytes a tile and a tile row of pixels (24 bytes a
pixel across): about 25 KB more for a picture of 912 tiles. Without that
memory the reply has one palette (form 2 still).

(1.1) **T8**: the picture's colours as 1.0's (its own when it has
`colours` or fewer, else median cut to them), then Floyd-Steinberg, a row at
a time into the box's row; the rows above and below the picture are the
margin's.

Only rows are ever held, never the whole picture, so it works on an ESP32
with no PSRAM. Memory: the file itself (96 KB at most, and less when the heap
is short), and for the conversion what is left of a 168 KB pool (and of what
the heap has free, less 24 KB). A picture shown 368 pixels wide needs about
30-50 KB besides its file; a progressive JPEG needs its coefficients: about
10 bytes a block at 1/8, 16 at 1/4, 40 at 1/2 (a 400 x 300 one about 46 KB).
One that does not fit is refused with status 7 and the X16 decodes it itself.

The reply goes through an 8 KB ring as it is made, so the first tile rows
are on their way while the rest are diffused. The work runs in a FreeRTOS
task of its own (14 KB of stack from Veranda Zimodem 1.1, 12 KB before; on core 0), so the modem's loop goes on
serving the serial line and the other connections.
